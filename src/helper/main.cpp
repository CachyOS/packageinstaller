// SPDX-License-Identifier: GPL-3.0-or-later
//
// cachyos-pi-helper: the only part of the package installer that runs as root.
// It is started through pkexec and accepts a fixed set of verbs, which it maps
// to pacman invocations. Package names are validated and never reach a shell.
//
// The "pacman" verb exists for paru, which is started with this helper in place of
// sudo. It accepts only the three operations paru uses to install what it built, so
// that one authentication covers a whole build instead of one per step.
//
// One more verb ranks the mirrors with cachyos-rate-mirrors, which takes no arguments.

#include "shared.hpp"

#include "pi/names.hpp"

#include <cerrno>   // for errno, EINTR
#include <csignal>  // for signal
#include <cstdio>   // for stderr
#include <cstdlib>  // for getenv

#include <algorithm>     // for all_of, contains, find
#include <array>         // for array
#include <filesystem>    // for path, canonical, is_regular_file
#include <optional>      // for optional
#include <print>         // for println
#include <ranges>        // for ranges::*
#include <span>          // for span
#include <string>        // for string
#include <string_view>   // for string_view
#include <system_error>  // for error_code, generic_category
#include <utility>       // for pair
#include <vector>        // for vector

#include <sys/wait.h>  // for waitpid, WIFEXITED
#include <unistd.h>    // for fork, setsid, execve, _exit

namespace fs = std::filesystem;
using pi::utils::is_digit;
using pi::utils::is_lower;
using pi::utils::is_package_name;
using pi::utils::is_repo_target;
using namespace std::string_literals;
using namespace std::string_view_literals;

namespace {

constexpr auto kPacman      = "/usr/bin/pacman";
constexpr auto kPacmanConf  = "/usr/bin/pacman-conf";
constexpr auto kAskConflict = "--ask=4"sv;  // ALPM_QUESTION_CONFLICT_PKG = 1 << 2

// pkexec itself answers 126 and 127 when the user is not let through
constexpr int kRefused    = 2;
constexpr int kNotStarted = 127;

constexpr std::array kParuOperations{"--sync"sv, "--upgrade"sv, "--database"sv};

// besides --noconfirm, which every operation takes
constexpr std::array kParuOptions{
    std::pair{"--sync"sv, "--needed"sv},
    std::pair{"--database"sv, "--asdeps"sv},
    std::pair{"--database"sv, "--asexplicit"sv},
};

using Args      = std::vector<std::string>;
using Arguments = std::span<const std::string_view>;

/// What the helper starts: the program and its argv, argv[0] included.
struct Command {
    const char* program;
    Args args;
    bool allow_failure = false;
};
using Commands = std::vector<Command>;

constexpr auto is_package_file_name(std::string_view name) noexcept -> bool {
    constexpr auto kMarker = ".pkg.tar"sv;
    const auto marker      = name.rfind(kMarker);
    if (marker == std::string_view::npos || marker == 0) {
        return false;
    }
    const auto ending = name.substr(marker + kMarker.size());
    return ending.empty()
        || (ending.size() > 1 && ending.front() == '.'
            && std::ranges::all_of(ending.substr(1), [](char c) { return is_lower(c) || is_digit(c) || c == 'Z'; }));
}

auto resolve_package_file(std::string_view given) noexcept -> std::optional<std::string> {
    const fs::path path{given};
    if (!path.is_absolute()) {
        return std::nullopt;
    }
    // links and ".." are followed first, so the file that was checked is the one pacman is given
    std::error_code ec{};
    const auto resolved = fs::canonical(path, ec);
    if (ec || !is_package_file_name(resolved.filename().native()) || !fs::is_regular_file(resolved, ec)) {
        return std::nullopt;
    }
    return resolved.native();
}

template <typename T>
auto usage() noexcept -> std::optional<T> {
    std::println(stderr, "usage: cachyos-pi-helper install [--replace] [<pkg>...] [--asdeps <pkg>...] | remove <pkg>... | upgrade [--replace] | rate-mirrors\n"
                         "       cachyos-pi-helper pacman --sync|--upgrade|--database [options] -- <target>...");
    return std::nullopt;
}

template <typename T>
auto refuse(std::string_view what, std::string_view value) noexcept -> std::optional<T> {
    std::println(stderr, "cachyos-pi-helper: {} '{}'", what, value);
    return std::nullopt;
}

auto with_package_names(Args args, Arguments names) noexcept -> std::optional<Args> {
    if (names.empty()) {
        return usage<Args>();
    }
    args.emplace_back("--");
    for (const auto name : names) {
        if (!is_package_name(name)) {
            return refuse<Args>("invalid package name", name);
        }
        args.emplace_back(name);
    }
    return args;
}

// TODO(vnepogodin): also gucc function
auto c_strings(std::span<std::string> strings) noexcept -> std::vector<char*> {
    auto pointers = strings
        | std::ranges::views::transform([](std::string& text) { return text.data(); })
        | std::ranges::to<std::vector<char*>>();
    pointers.push_back(nullptr);
    return pointers;
}

auto exit_status_of(pid_t child) noexcept -> int {
    int status{};
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            return kNotStarted;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

#ifndef PI_HELPER_TESTING
auto configured_local_db_dir() noexcept -> fs::path {
    std::array<int, 2> fds{-1, -1};
    if (pipe(fds.data()) != 0) {
        return fs::path{"/var/lib/pacman/local"};
    }
    std::array args{"pacman-conf"s, "DBPath"s};
    std::array environment{"PATH=/usr/bin"s, "LC_ALL=C.UTF-8"s};
    auto argv = c_strings(args);
    auto envp = c_strings(environment);

    const pid_t child = fork();
    if (child < 0) {
        close(fds[0]);
        close(fds[1]);
        return fs::path{"/var/lib/pacman/local"};
    }
    if (child == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0) {
            _exit(kNotStarted);
        }
        close(fds[1]);
        execve(kPacmanConf, argv.data(), envp.data());
        _exit(kNotStarted);
    }

    close(fds[1]);
    std::string output;
    std::array<char, 256> buf{};
    for (;;) {
        const ssize_t n = read(fds[0], buf.data(), buf.size());
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            output.clear();
            break;
        }
        if (n == 0) {
            break;
        }
        output.append(buf.data(), static_cast<std::size_t>(n));
        if (output.size() >= 4096) {
            break;
        }
    }
    close(fds[0]);
    if (exit_status_of(child) != 0) {
        return fs::path{"/var/lib/pacman/local"};
    }
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
        output.pop_back();
    }
    return output.empty() ? fs::path{"/var/lib/pacman/local"} : fs::path{output} / "local";
}
#endif

auto local_db_dir() noexcept -> fs::path {
#ifdef PI_HELPER_TESTING
    if (const char* dir = std::getenv("CACHYOS_PI_HELPER_LOCALDB"); dir != nullptr) {
        return fs::path{dir};
    }
    return {};
#else
    return configured_local_db_dir();
#endif
}

constexpr auto split_local_dirname(std::string_view dirname) noexcept -> std::string_view {
    const auto rel_dash = dirname.rfind('-');
    if (rel_dash == std::string_view::npos || rel_dash == 0 || rel_dash + 1 >= dirname.size()) {
        return {};
    }
    const auto ver_dash = dirname.rfind('-', rel_dash - 1);
    if (ver_dash == std::string_view::npos || ver_dash == 0 || ver_dash + 1 >= rel_dash) {
        return {};
    }
    return dirname.substr(0, ver_dash);
}

auto filter_uninstalled(std::span<const std::string_view> candidates) noexcept -> std::vector<std::string_view> {
    const auto local_dir = local_db_dir();
    if (local_dir.empty()) {
        return {candidates.begin(), candidates.end()};
    }
    std::error_code ec{};
    std::vector<std::string> installed;
    for (const auto& entry : fs::directory_iterator(local_dir, ec)) {
        if (ec) {
            break;
        }
        std::error_code entry_ec{};
        if (!entry.is_directory(entry_ec) || !fs::is_regular_file(entry.path() / "desc", entry_ec)) {
            continue;
        }
        const auto dirname = entry.path().filename().native();
        if (const auto pkg = split_local_dirname(dirname); !pkg.empty()) {
            installed.emplace_back(pkg);
        }
    }
    std::vector<std::string_view> out;
    out.reserve(candidates.size());
    for (const auto dep : candidates) {
        if (!std::ranges::contains(installed, dep)) {
            out.push_back(dep);
        }
    }
    return out;
}

auto install_commands(Arguments rest) noexcept -> std::optional<Commands> {
    Args sync_args{"pacman", "-S", "--noconfirm", "--needed"};
    if (!rest.empty() && rest.front() == "--replace"sv) {
        sync_args.emplace_back(kAskConflict);
        rest = rest.subspan(1);
    }
    const auto asdeps_pos = std::ranges::find(rest, "--asdeps"sv);
    const Arguments explicit_pkgs{rest.begin(), asdeps_pos};
    const Arguments optional_pkgs{asdeps_pos == rest.end() ? rest.end() : asdeps_pos + 1, rest.end()};
    if (explicit_pkgs.empty() && optional_pkgs.empty()) {
        return usage<Commands>();
    }
    if (asdeps_pos != rest.end() && optional_pkgs.empty()) {
        return usage<Commands>();
    }

    sync_args.emplace_back("--");
    for (const auto name : explicit_pkgs) {
        if (!is_package_name(name)) {
            return refuse<Commands>("invalid package name", name);
        }
        sync_args.emplace_back(name);
    }

    std::vector<std::string_view> dedup_optionals;
    for (const auto dep : optional_pkgs) {
        if (!is_package_name(dep)) {
            return refuse<Commands>("invalid package name", dep);
        }
        if (std::ranges::contains(explicit_pkgs, dep)) {
            return refuse<Commands>("duplicate package name", dep);
        }
        if (!std::ranges::contains(dedup_optionals, dep)) {
            dedup_optionals.emplace_back(dep);
            sync_args.emplace_back(dep);
        }
    }

    Commands commands;
    commands.push_back(Command{kPacman, std::move(sync_args)});
    if (!dedup_optionals.empty()) {
        if (const auto new_optionals = filter_uninstalled(dedup_optionals); !new_optionals.empty()) {
            Args asdeps_args{"pacman", "-D", "--noconfirm", "--asdeps", "--"};
            for (const auto dep : new_optionals) {
                asdeps_args.emplace_back(dep);
            }
            commands.push_back(Command{kPacman, std::move(asdeps_args), true});
        }
    }
    return commands;
}

auto paru_target(std::string_view operation, std::string_view target) noexcept -> std::optional<std::string> {
    if (operation == "--upgrade"sv) {
        return resolve_package_file(target);
    }
    const bool valid = operation == "--sync"sv ? is_repo_target(target) : is_package_name(target);
    return valid ? std::optional<std::string>{target} : std::nullopt;
}

auto pacman_for_paru(Arguments arguments) noexcept -> std::optional<Args> {
    if (arguments.size() < 3) {
        return usage<Args>();
    }
    const auto operation = arguments.front();
    if (!std::ranges::contains(kParuOperations, operation)) {
        return refuse<Args>("pacman operation is not allowed:", operation);
    }
    Args args{"pacman", std::string{operation}};

    const auto separator = std::ranges::find(arguments, "--"sv);
    for (const auto option : Arguments{arguments.begin() + 1, separator}) {
        if (option != "--noconfirm"sv && !std::ranges::contains(kParuOptions, std::pair{operation, option})) {
            return refuse<Args>("pacman option is not allowed here:", option);
        }
        args.emplace_back(option);
    }
    const Arguments targets{separator == arguments.end() ? separator : separator + 1, arguments.end()};
    if (targets.empty()) {
        return usage<Args>();
    }
    args.emplace_back("--");
    for (const auto given : targets) {
        auto target = paru_target(operation, given);
        if (!target) {
            return refuse<Args>("invalid target", given);
        }
        args.push_back(std::move(*target));
    }
    return args;
}

auto pacman_args(Arguments arguments) noexcept -> std::optional<Args> {
    if (arguments.empty()) {
        return usage<Args>();
    }
    const auto verb = arguments.front();
    const auto rest = arguments.subspan(1);
    if (verb == "remove"sv) {
        return with_package_names({"pacman", "-Rs", "--noconfirm"}, rest);
    }
    if (verb == "upgrade"sv) {
        if (rest.empty()) {
            return Args{"pacman", "-Syu", "--noconfirm"};
        }
        if (rest.size() == 1 && rest.front() == "--replace"sv) {
            return Args{"pacman", "-Su", "--noconfirm", std::string{kAskConflict}};
        }
        return usage<Args>();
    }
    if (verb == "pacman"sv) {
        return pacman_for_paru(rest);
    }
    return usage<Args>();
}

auto command_for(Arguments arguments) noexcept -> std::optional<Commands> {
    if (arguments.empty()) {
        return usage<Commands>();
    }
    if (arguments.size() == 1 && arguments.front() == "rate-mirrors"sv) {
        return Commands{Command{helper::kRateMirrors, {"cachyos-rate-mirrors"}}};
    }
    if (arguments.front() == "install"sv) {
        return install_commands(arguments.subspan(1));
    }
    auto args = pacman_args(arguments);
    if (!args) {
        return std::nullopt;
    }
    return Commands{Command{kPacman, std::move(*args)}};
}

auto program_path(const char* program) noexcept -> std::string {
#ifdef PI_HELPER_TESTING
    // the tests keep stand-ins for both programs in one directory
    if (const char* directory = std::getenv("CACHYOS_PI_HELPER_BINDIR"); directory != nullptr) {
        return (fs::path{directory} / fs::path{program}.filename()).native();
    }
#endif
    return program;
}

[[noreturn]] void exec_in_own_session(const char* program, char* const* argv, char* const* envp) noexcept {
    // out of reach of the caller's terminal and of a signal to its process group
    if (setsid() < 0) {
        std::println(stderr, "cachyos-pi-helper: cannot start a session: {}", std::generic_category().message(errno));
        _exit(kNotStarted);
    }
    execve(program, argv, envp);
    std::println(stderr, "cachyos-pi-helper: cannot run {}: {}", program, std::generic_category().message(errno));
    _exit(kNotStarted);
}

auto run_one(Command& command) noexcept -> int {
    // TODO(vnepogodin): copy gucc code into here for now
    std::array environment{"PATH=/usr/bin"s, "LC_ALL=C.UTF-8"s};
    auto& args         = command.args;
    const auto program = program_path(command.program);
    // the app tells a refused authentication by the absence of this line
    std::println(stderr, "{}{}", helper::kStarted, args | std::ranges::views::join_with(' ') | std::ranges::to<std::string>());
    const auto argv = c_strings(args);
    const auto envp = c_strings(environment);

    // the app starts as a process group leader, which cannot start a session
    const pid_t child = fork();
    if (child < 0) {
        std::println(stderr, "cachyos-pi-helper: cannot fork: {}", std::generic_category().message(errno));
        return kNotStarted;
    }
    if (child == 0) {
        exec_in_own_session(program.c_str(), argv.data(), envp.data());
    }
    return exit_status_of(child);
}

auto run(Commands& commands) noexcept -> int {
    // pacman goes on when whoever reads its output is gone
    std::signal(SIGPIPE, SIG_IGN);

    for (auto& command : commands) {
        if (const int status = run_one(command); status != 0) {
            if (command.allow_failure) {
                std::println(stderr, "cachyos-pi-helper: warning: could not mark optional packages as dependencies (exit code {})", status);
                continue;
            }
            return status;
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const auto arguments = std::span{argv, static_cast<std::size_t>(argc)}
        | std::ranges::views::drop(1)
        | std::ranges::to<std::vector<std::string_view>>();

    auto commands = command_for(arguments);
    return commands ? run(*commands) : kRefused;
}

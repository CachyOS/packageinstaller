// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"

#include "pi/file_utils.hpp"
#include "pi/pacman_conf.hpp"
#include "test_temp_root.hpp"

#include <alpm.h>

#include <format>
#include <string>
#include <string_view>
#include <vector>

using namespace std::string_view_literals;

namespace {

constexpr auto kOrderedRepositories = R"([options]
RootDir = /
DBPath = /var/lib/pacman/
IgnorePkg = linux
IgnorePkg = mesa
IgnoreGroup = gnome
[cachyos-v3]
Server = https://example.org/$repo
[core]
[extra]
)"sv;

constexpr auto kOptionsInRepository = R"([core]
IgnorePkg = linux
DBPath = /tmp
)"sv;

constexpr auto kResolvedOptions = R"([options]
RootDir = /alternate root
DBPath = /absolute/db
HoldPkg = linux-* glibc
HoldPkg = pacman?
Architecture = x86_64
Architecture = x86_64_v3
CacheDir = /cache one
CacheDir = /cache2
GPGDir = /key rings/pacman
AssumeInstalled = sh=1.0
AssumeInstalled = virtual
[core]
RootDir = /ignored
GPGDir = /ignored
HoldPkg = ignored
)"sv;

constexpr auto kRepeatedOptionsSection = R"([options]
[core]
[options]
IgnorePkg = a
)"sv;

constexpr auto kRepositoryUsage = R"([options]
Usage = Install
[search]
Usage = Search
[mixed]
Usage = Upgrade Sync
Usage = Install Sync
[full]
Usage = All
[default]
)"sv;

constexpr auto kIncludedRepository = R"([index]
Usage = Search
SigLevel = DatabaseOptional
)"sv;

constexpr auto kSignatureLevels = R"([options]
SigLevel = TrustAll DatabaseOptional
[inherit]
[strict]
SigLevel = Required
SigLevel = PackageOptional DatabaseTrustedOnly
[disabled]
SigLevel = Never TrustedOnly
[database]
SigLevel = DatabaseRequired
[optional]
SigLevel = Optional TrustedOnly
SigLevel = DatabaseTrustAll PackageNever
[off]
SigLevel = Required TrustedOnly Never
)"sv;

constexpr auto kInvalidGlobalSigLevel = R"([options]
SigLevel = Optional DatabaseTrustOnly
[core]
SigLevel = Required
)"sv;

constexpr auto kInvalidRepoSigLevels = R"([core]
SigLevel = PackageRequired Database
[empty]
SigLevel =
)"sv;

constexpr auto kConfigWithInclude = R"([options]
RootDir = {}
Architecture = auto
Include = {}
)"sv;

}  // namespace

TEST_CASE("pacman_conf parse")
{
    SECTION("options and repositories in order")
    {
        const auto config = pi::pacman_conf::parse(kOrderedRepositories);
        CHECK_EQ(config.db_path, "/var/lib/pacman/");
        CHECK_EQ(config.repos, std::vector<std::string>{"cachyos-v3", "core", "extra"});
        CHECK_EQ(config.ignore_pkg, std::vector<std::string>{"linux", "mesa"});
        CHECK_EQ(config.ignore_group, std::vector<std::string>{"gnome"});
    }
    SECTION("keys outside options are ignored")
    {
        const auto config = pi::pacman_conf::parse(kOptionsInRepository);
        CHECK_EQ(config.db_path, "/var/lib/pacman/");
        CHECK(config.ignore_pkg.empty());
        REQUIRE_EQ(config.repos.size(), 1);
    }
    SECTION("resolved options preserve order, patterns and paths")
    {
        const auto config = pi::pacman_conf::parse(kResolvedOptions);
        CHECK_EQ(config.root_dir, "/alternate root");
        CHECK_EQ(config.db_path, "/absolute/db");
        CHECK_EQ(config.hold_pkg, std::vector<std::string>{"linux-*", "glibc", "pacman?"});
        CHECK_EQ(config.architectures, std::vector<std::string>{"x86_64", "x86_64_v3"});
        CHECK_EQ(config.cache_dirs, std::vector<std::string>{"/cache one", "/cache2"});
        CHECK_EQ(config.gpg_dir, "/key rings/pacman");
        CHECK_EQ(config.assume_installed, std::vector<std::string>{"sh=1.0", "virtual"});
    }
    SECTION("a second options section still counts")
    {
        const auto config = pi::pacman_conf::parse(kRepeatedOptionsSection);
        CHECK_EQ(config.repos, std::vector<std::string>{"core"});
        CHECK_EQ(config.ignore_pkg, std::vector<std::string>{"a"});
    }
    SECTION("usage is accumulated per repository")
    {
        const auto config = pi::pacman_conf::parse(kRepositoryUsage);
        CHECK_EQ(config.usage_for("search").value(), ALPM_DB_USAGE_SEARCH);
        CHECK_EQ(config.usage_for("mixed").value(), ALPM_DB_USAGE_UPGRADE | ALPM_DB_USAGE_SYNC | ALPM_DB_USAGE_INSTALL);
        CHECK_EQ(config.usage_for("full").value(), ALPM_DB_USAGE_ALL);
        CHECK_EQ(config.usage_for("default").value(), ALPM_DB_USAGE_ALL);
    }
    SECTION("empty output")
    {
        const auto config = pi::pacman_conf::parse(""sv);
        CHECK_EQ(config.db_path, "/var/lib/pacman/");
        CHECK(config.repos.empty());
    }
}

TEST_CASE("pacman_conf resolves signature policy in directive order")
{
    constexpr int checks         = ALPM_SIG_PACKAGE | ALPM_SIG_DATABASE;
    constexpr int package_trust  = ALPM_SIG_PACKAGE_MARGINAL_OK | ALPM_SIG_PACKAGE_UNKNOWN_OK;
    constexpr int database_trust = ALPM_SIG_DATABASE_MARGINAL_OK | ALPM_SIG_DATABASE_UNKNOWN_OK;
    const auto config            = pi::pacman_conf::parse(kSignatureLevels);
    CHECK_EQ(config.default_siglevel().value(), checks | ALPM_SIG_DATABASE_OPTIONAL | package_trust | database_trust);
    CHECK_EQ(config.siglevel_for("inherit").value(), ALPM_SIG_USE_DEFAULT);
    CHECK_EQ(config.siglevel_for("strict").value(), checks | ALPM_SIG_PACKAGE_OPTIONAL | package_trust);
    CHECK_EQ(config.siglevel_for("disabled").value(), ALPM_SIG_DATABASE_OPTIONAL);
    CHECK_EQ(config.siglevel_for("database").value(), checks | package_trust | database_trust);
    CHECK_EQ(config.siglevel_for("optional").value(),
        ALPM_SIG_PACKAGE_OPTIONAL | ALPM_SIG_DATABASE | ALPM_SIG_DATABASE_OPTIONAL | database_trust);
    CHECK_EQ(config.siglevel_for("off").value(), 0);
}

TEST_CASE("pacman_conf without a signature policy keeps libalpm defaults")
{
    pi::pacman_conf::Config config;
    config.repo_siglevel["partial"] = {"DatabaseOptional"};
    config.repo_siglevel["unset"]   = {};
    CHECK_EQ(config.default_siglevel().value(), 0);
    CHECK_EQ(config.siglevel_for("unknown").value(), ALPM_SIG_USE_DEFAULT);
    CHECK_EQ(config.siglevel_for("unset").value(), ALPM_SIG_USE_DEFAULT);
    CHECK_EQ(config.siglevel_for("partial").value(), ALPM_SIG_DATABASE | ALPM_SIG_DATABASE_OPTIONAL);
}

TEST_CASE("pacman_conf rejects invalid signature directives")
{
    const auto global = pi::pacman_conf::parse(kInvalidGlobalSigLevel);
    const auto level  = global.default_siglevel();
    REQUIRE_FALSE(level);
    CHECK_EQ(level.error().code, pi::ErrorCode::InvalidArgument);
    CHECK(level.error().context.contains("DatabaseTrustOnly"));
    CHECK_FALSE(global.siglevel_for("core"));

    const auto repos = pi::pacman_conf::parse(kInvalidRepoSigLevels);
    CHECK_FALSE(repos.siglevel_for("core"));
    CHECK_FALSE(repos.siglevel_for("empty"));
}

TEST_CASE("read_checked uses pacman-conf to resolve the requested file")
{
    const pi::tests::TempRoot root{"pi-config"};
    const auto file  = root.path() / "pacman.conf";
    const auto repos = root.path() / "repos.conf";
    REQUIRE(pi::file_utils::write_file(repos.native(), kIncludedRepository));
    REQUIRE(pi::file_utils::write_file(file.native(), std::format(kConfigWithInclude, root.path().native(), repos.native())));
    const auto config = pi::pacman_conf::read_checked(file.native());
    REQUIRE(config);
    CHECK_EQ(config->db_path, (root.path() / "var/lib/pacman/").native());
    REQUIRE_FALSE(config->architectures.empty());
    CHECK_NE(config->architectures.front(), "auto");
    CHECK_EQ(config->repos, std::vector<std::string>{"index"});
    CHECK_EQ(config->usage_for("index").value(), ALPM_DB_USAGE_SEARCH);
    CHECK_EQ(config->default_siglevel().value(), ALPM_SIG_PACKAGE | ALPM_SIG_DATABASE);
    CHECK_EQ(config->siglevel_for("index").value(), ALPM_SIG_PACKAGE | ALPM_SIG_DATABASE | ALPM_SIG_DATABASE_OPTIONAL);
}

TEST_CASE("read_checked propagates pacman-conf errors")
{
    const pi::tests::TempRoot root{"pi-config"};
    const auto config = pi::pacman_conf::read_checked((root.path() / "missing.conf").native());
    REQUIRE_FALSE(config);
    CHECK_EQ(config.error().code, pi::ErrorCode::SubprocessFailed);
}

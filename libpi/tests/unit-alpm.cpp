// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/alpm.hpp"
#include "test_alpm_db.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace std::string_view_literals;

namespace {

constexpr auto kDependencyLookupConfig = R"([search]
Usage = Search
[mixed]
Usage = Install Sync
Usage = Upgrade
[default]
)"sv;

constexpr auto kUnknownUsageConfig = R"([core]
Usage = Search Bogus
)"sv;

struct InstalledDb : pi::tests::AlpmDb {
    InstalledDb() {
        local({.name = "foo", .version = "1.0-1", .description = "The foo package",
            .url = "https://example.org/foo", .licenses = "GPL-3.0-or-later", .depends = "bar>=1",
            .install_size = 1024, .install_date = 1700000000});
        local({.name = "bar", .version = "2.0-1", .depends = "glibc", .install_date = 1700000100});
        config.ignore_pkg = {"bar"};
    }
};

}  // namespace

TEST_CASE("vercmp")
{
    CHECK(pi::alpm::vercmp("10", "10-1") == 0);
    CHECK(pi::alpm::vercmp("10-2", "10") == 0);
    CHECK(pi::alpm::vercmp("10-1", "10-2") < 0);
    CHECK(pi::alpm::vercmp("1.9.3-2", "1.10.2-1") < 0);
    CHECK(pi::alpm::vercmp("1:0.1-1", "9.9-1") > 0);
    CHECK(pi::alpm::vercmp("1.0", "1.0") == 0);
    CHECK(pi::alpm::vercmp("1.0a", "1.0") < 0);
}

TEST_CASE("for_each_package")
{
    const InstalledDb db;
    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE(handle);
    std::vector<std::string> names;
    handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
        names.emplace_back(pkg.name);
        CHECK_EQ(pkg.repo, pi::alpm::kLocal);
        if (pkg.name == "bar") {
            CHECK(pkg.ignored);
            return;
        }
        CHECK_EQ(pkg.version, "1.0-1");
        CHECK_EQ(pkg.installed_version, "1.0-1");
        CHECK_EQ(pkg.description, "The foo package");
        CHECK_EQ(pkg.url, "https://example.org/foo");
        CHECK_EQ(pkg.depends.to<std::vector<std::string>>(), std::vector<std::string>{"bar"});
        CHECK_EQ(pkg.licenses.to<std::vector<std::string>>(), std::vector<std::string>{"GPL-3.0-or-later"});
        CHECK_EQ(pkg.install_size, 1024);
        CHECK_EQ(pkg.install_date, 1700000000);
        CHECK_FALSE(pkg.ignored);
        CHECK_FALSE(pkg.upgradable);
    });
    std::ranges::sort(names);
    CHECK_EQ(names, std::vector<std::string>{"bar", "foo"});
}

TEST_CASE("the first sync repository wins and foreign packages follow")
{
    InstalledDb db;
    db.repo("preferred", {{.name = "foo", .version = "2-1", .depends = "bar"}});
    db.repo("fallback", {{.name = "foo", .version = "3-1", .depends = "bar"}});
    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE(handle);
    std::vector<std::string> names;
    handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
        names.emplace_back(pkg.name);
        if (pkg.name == "foo") {
            CHECK_EQ(pkg.repo, "preferred");
            CHECK_EQ(pkg.version, "2-1");
            CHECK_EQ(pkg.installed_version, "1.0-1");
            CHECK_EQ(pkg.install_date, 1700000000);
            CHECK(pkg.upgradable);
        } else {
            CHECK(pkg.repo == pi::alpm::kLocal);
            CHECK_EQ(pkg.install_date, 1700000100);
        }
    });
    CHECK_EQ(names, std::vector<std::string>{"foo", "bar"});
}

TEST_CASE("catalog keeps the recorded install source independent of the sync winner") {
    pi::tests::AlpmDb db;
    db.local({.name = "moved", .installed_repo = "fallback"});
    db.local({.name = "foreign", .installed_repo = "Retired-Repo"});
    db.local({.name = "untagged"});
    db.repo("preferred", {{.name = "moved"}, {.name = "untagged"}, {.name = "new"}});
    db.repo("fallback", {{.name = "moved"}});

    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE(handle);
    using Sources = std::map<std::string, std::pair<std::string, std::string>>;
    Sources actual;
    handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
        REQUIRE(actual.try_emplace(std::string{pkg.name}, pkg.repo, pkg.installed_repo).second);
    });
    Sources expected{{"moved", {"preferred", ""}}, {"foreign", {"local", ""}},
        {"untagged", {"preferred", ""}}, {"new", {"preferred", ""}}};
#if defined(PI_HAVE_ALPM_INSTALLED_DB) && PI_HAVE_ALPM_INSTALLED_DB
    expected.at("moved").second   = "fallback";
    expected.at("foreign").second = "Retired-Repo";
#endif
    CHECK_EQ(actual, expected);
}

TEST_CASE("TextList")
{
    CHECK(pi::alpm::TextList<const char>{}.to<std::vector<std::string>>().empty());

    std::vector<std::string> depends;
    {
        pi::tests::AlpmDb db;
        db.local({.name = "app", .depends = "zlib>=1\nacl\nlibpng"});
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);
        handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
            depends = pkg.depends.to<std::vector<std::string>>();
        });
    }
    CHECK_EQ(depends, std::vector<std::string>{"zlib", "acl", "libpng"});
}

TEST_CASE("unsatisfied")
{
    InstalledDb db;
    db.local({.name = "local-provider", .provides = "renderer"});
    db.repo("extra", {{.name = "foo-alternative", .provides = "foo=2"}});
    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE(handle);
    const std::vector<std::string> depends{"bar", "bar>=2", "bar>=3", "foo>=2", "renderer", "renderer>=1", "nope"};
    CHECK_EQ(handle->unsatisfied(depends), std::vector<std::string>{"bar>=3", "renderer>=1", "nope"});
}

TEST_CASE("unsatisfied honors AssumeInstalled versions")
{
    pi::tests::AlpmDb db;
    db.config.assume_installed = {"virtual=2", "unversioned"};
    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE(handle);
    const std::vector<std::string> depends{"virtual>=2", "virtual>2", "unversioned", "unversioned>=1"};
    CHECK_EQ(handle->unsatisfied(depends), std::vector<std::string>{"virtual>2", "unversioned>=1"});
}

TEST_CASE("a database that cannot be opened")
{
    const auto handle = pi::alpm::Handle::open({.db_path = "relative/path", .repos = {}, .ignore_pkg = {}, .ignore_group = {}});
    REQUIRE_FALSE(handle);
    CHECK_FALSE(handle.error().context.empty());
}

TEST_CASE("repository usage limits dependency resolution to install-enabled databases")
{
    pi::tests::AlpmDb db;
    db.repo("search", {{.name = "search-pkg"}});
    db.repo("mixed", {{.name = "mixed-pkg"}});
    db.repo("default", {{.name = "default-pkg"}});
    auto config       = pi::pacman_conf::parse(kDependencyLookupConfig);
    config.db_path    = db.config.db_path;
    const auto handle = pi::alpm::Handle::open(config);
    REQUIRE(handle);
    const std::vector<std::string> deps{"search-pkg", "mixed-pkg", "default-pkg"};
    CHECK_EQ(handle->unsatisfied(deps), std::vector<std::string>{"search-pkg"});
}

TEST_CASE("opening a config propagates invalid settings")
{
    pi::tests::AlpmDb db;
    SECTION("unknown usage")
    {
        db.config         = pi::pacman_conf::parse(kUnknownUsageConfig);
        db.config.db_path = db.root.path().native();
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE_FALSE(handle);
        CHECK(handle.error().context.contains("Bogus"));
    }
    SECTION("invalid AssumeInstalled")
    {
        db.config.assume_installed = {"=1"};
        const auto handle          = pi::alpm::Handle::open(db.config);
        REQUIRE_FALSE(handle);
        CHECK(handle.error().context.contains("AssumeInstalled"));
    }
    SECTION("missing RootDir")
    {
        db.config.root_dir = (db.root.path() / "missing").native();
        CHECK_FALSE(pi::alpm::Handle::open(db.config));
    }
}

TEST_CASE("failed repository registration")
{
    pi::tests::AlpmDb db;
    db.config.repos   = {"extra", "extra"};
    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE_FALSE(handle);
    CHECK(handle.error().context.contains("extra"));
}

TEST_CASE("open accepts a fresh database directory")
{
    const pi::tests::TempRoot root{"pi-alpm"};
    pi::pacman_conf::Config config;
    config.db_path = root.path().native();
    CHECK(pi::alpm::Handle::open(config));
}

TEST_CASE("checkupdates database follows local directory symlink")
{
    pi::tests::AlpmDb db;
    const auto updates = db.root.path() / "updates";
    REQUIRE(std::filesystem::create_directory(updates));
    std::filesystem::create_directory_symlink("../local", updates / "local");
    db.config.db_path = updates.native();
    CHECK(pi::alpm::Handle::open(db.config));
}

TEST_CASE("for_each_package reports bidirectional conflicts and optdepends metadata")
{
    SECTION("sync conflicts with installed")
    {
        pi::tests::AlpmDb db;
        db.local({.name = "wine", .version = "11.22-1"});
        db.repo("extra", {
            {.name = "wine-staging", .version = "11.22-1", .provides = "wine=11.22", .conflicts = "wine"},
            {.name = "foo", .version = "1.0-1", .conflicts = "wine"},
        });
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);
        std::map<std::string, std::pair<std::vector<std::string>, bool>> conflicts;
        handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
            std::vector<std::string> names{pkg.conflicts_installed.begin(), pkg.conflicts_installed.end()};
            conflicts.emplace(std::string{pkg.name}, std::pair{std::move(names), pkg.replaces_installed});
        });
        CHECK_EQ(conflicts.at("wine-staging").first, std::vector<std::string>{"wine"});
        CHECK(conflicts.at("wine-staging").second);
        CHECK_EQ(conflicts.at("foo").first, std::vector<std::string>{"wine"});
        CHECK_FALSE(conflicts.at("foo").second);
    }
    SECTION("installed conflicts with sync")
    {
        pi::tests::AlpmDb db;
        db.local({.name = "wine-staging", .version = "11.22-1", .provides = "wine=11.22", .conflicts = "wine"});
        db.repo("extra", {{.name = "wine", .version = "11.22-1"}});
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);
        handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
            if (pkg.name == "wine") {
                CHECK_EQ(pkg.conflicts_installed, std::vector<std::string_view>{"wine-staging"});
                CHECK(pkg.replaces_installed);
            }
        });
    }
    SECTION("optdepends prefer installed virtual provider")
    {
        pi::tests::AlpmDb db;
        db.local({.name = "pipewire-jack", .version = "1.0-1", .provides = "jack"});
        db.repo("extra", {
            {.name = "jack2", .version = "1.9.22-1", .provides = "jack"},
            {.name = "pipewire-jack", .version = "1.0-1", .provides = "jack"},
            {.name = "app", .version = "1.0-1", .optdepends = "jack: audio routing\nextra-codec\naur-only-tool: external helper"},
            {.name = "extra-codec", .version = "2.0-1", .description = "Fallback codec description"},
        });
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);
        bool checked = false;
        handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
            if (pkg.name != "app") {
                return;
            }
            checked = true;
            REQUIRE_EQ(pkg.opt_depends.size(), 3);
            CHECK_EQ(pkg.opt_depends[0].name, "jack");
            CHECK_EQ(pkg.opt_depends[0].package_name, "pipewire-jack");
            CHECK_EQ(pkg.opt_depends[0].description, "audio routing");
            CHECK(pkg.opt_depends[0].installed);
            CHECK(pkg.opt_depends[0].available);

            CHECK_EQ(pkg.opt_depends[1].name, "extra-codec");
            CHECK_EQ(pkg.opt_depends[1].package_name, "extra-codec");
            CHECK_EQ(pkg.opt_depends[1].description, "Fallback codec description");
            CHECK_FALSE(pkg.opt_depends[1].installed);
            CHECK(pkg.opt_depends[1].available);

            CHECK_EQ(pkg.opt_depends[2].name, "aur-only-tool");
            CHECK(pkg.opt_depends[2].package_name.empty());
            CHECK_EQ(pkg.opt_depends[2].description, "external helper");
            CHECK_FALSE(pkg.opt_depends[2].installed);
            CHECK_FALSE(pkg.opt_depends[2].available);
        });
        CHECK(checked);
    }
}

TEST_CASE("discover_optionals filters satisfied and unavailable candidates")
{
    pi::tests::AlpmDb db;
    db.local({.name = "already-installed"});
    db.local({.name = "pipewire-jack", .provides = "jack"});
    db.repo("extra", {
        {.name = "jack2", .provides = "jack"},
        {.name = "app", .depends = "pulled-dep",
            .optdepends = "already-installed: skipped local\njack: skipped satisfied\npulled-dep: skipped in add list\nmissing-aur: skipped\naddon-a: adds feature A"},
        {.name = "pulled-dep"},
        {.name = "companion-pkg", .description = "Curated companion"},
        {.name = "addon-a"},
    });
    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE(handle);
    const std::vector<std::string> targets{"app"};
    const std::vector<std::string> companions{"companion-pkg", "already-installed"};
    const auto opts = handle->discover_optionals(targets, companions);
    REQUIRE_EQ(opts.size(), 2);
    CHECK_EQ(opts[0], (pi::alpm::OptionalCandidate{.name = "companion-pkg", .description = "Curated companion", .companion = true}));
    CHECK_EQ(opts[1], (pi::alpm::OptionalCandidate{.name = "addon-a", .description = "adds feature A", .companion = false}));
}

TEST_CASE("plan handles conflicts, replacements, removals, and optional targets")
{
    SECTION("drop-in conflict with dependents")
    {
        pi::tests::AlpmDb db;
        db.local({.name = "wine", .version = "11.22-1"});
        db.local({.name = "winetricks", .version = "20260101-1", .depends = "wine"});
        db.repo("extra", {{.name = "wine-staging", .version = "11.22-1", .provides = "wine=11.22", .conflicts = "wine", .download_size = 2048}});
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);
        const std::vector<std::string> targets{"wine-staging"};
        const auto res = handle->plan(pi::alpm::PlanOp::Install, targets);
        REQUIRE_FALSE(res.error);
        CHECK_EQ(res.download_size, 2048);
        REQUIRE_EQ(res.conflicts.size(), 1);
        CHECK_EQ(res.conflicts[0], (pi::alpm::ConflictPair{.incoming = "wine-staging", .removing = "wine", .removing_version = "11.22-1", .drop_in = true}));
        REQUIRE_EQ(res.items.size(), 2);
        CHECK_EQ(res.items[0].name, "wine");
        CHECK(res.items[0].removing);
        CHECK(res.items[0].conflict);
        CHECK_EQ(res.items[1].name, "wine-staging");
        CHECK_FALSE(res.items[1].removing);
        CHECK(res.items[1].requested);
    }
    SECTION("destructive and unresolvable conflicts")
    {
        pi::tests::AlpmDb db;
        db.local({.name = "alpha"});
        db.local({.name = "old-lib"});
        db.local({.name = "app", .depends = "old-lib"});
        db.repo("extra", {
            {.name = "beta", .conflicts = "alpha"},
            {.name = "new-pkg", .version = "2.0-1", .conflicts = "old-lib"},
        });
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);

        const std::vector<std::string> dest_targets{"beta"};
        const auto dest = handle->plan(pi::alpm::PlanOp::Install, dest_targets);
        REQUIRE_FALSE(dest.error);
        REQUIRE_EQ(dest.conflicts.size(), 1);
        CHECK_FALSE(dest.conflicts[0].drop_in);
        CHECK_EQ(dest.conflicts[0].removing, "alpha");

        const std::vector<std::string> blocked_targets{"new-pkg"};
        const auto blocked = handle->plan(pi::alpm::PlanOp::Install, blocked_targets);
        CHECK_EQ(blocked.error.kind, pi::alpm::PlanErrorKind::ConflictBlocked);
        CHECK_EQ(blocked.error.causing_incoming, "new-pkg");
        CHECK_EQ(blocked.error.causing_removing, "old-lib");
        CHECK_EQ(blocked.error.dependents, std::vector<std::string>{"app"});
    }
    SECTION("upgrade conflict and upgrade replaces")
    {
        {
            pi::tests::AlpmDb db;
            db.local({.name = "jack2", .version = "1.9.22-1", .provides = "jack"});
            db.local({.name = "app", .version = "1.0-1", .depends = "jack"});
            db.repo("extra", {
                {.name = "jack2", .version = "1.9.22-1", .provides = "jack"},
                {.name = "app", .version = "1.0-2", .depends = "pipewire-jack"},
                {.name = "pipewire-jack", .version = "1:1.2.7-1", .provides = "jack", .conflicts = "jack2"},
            });
            const auto handle = pi::alpm::Handle::open(db.config);
            REQUIRE(handle);
            const auto res = handle->plan(pi::alpm::PlanOp::Upgrade, {});
            REQUIRE_FALSE(res.error);
            REQUIRE_EQ(res.conflicts.size(), 1);
            CHECK_EQ(res.conflicts[0].incoming, "pipewire-jack");
            CHECK_EQ(res.conflicts[0].removing, "jack2");
            CHECK(res.conflicts[0].drop_in);
        }
        {
            pi::tests::AlpmDb db;
            db.local({.name = "sdl2", .version = "2.30-1"});
            db.repo("extra", {{.name = "sdl2-compat", .version = "2.32-1", .provides = "sdl2=2.32", .conflicts = "sdl2", .replaces = "sdl2"}});
            const auto handle = pi::alpm::Handle::open(db.config);
            REQUIRE(handle);
            const auto res = handle->plan(pi::alpm::PlanOp::Upgrade, {});
            REQUIRE_FALSE(res.error);
            CHECK(res.conflicts.empty());
            CHECK_EQ(res.replaced, std::vector<std::string>{"sdl2"});
            REQUIRE_EQ(res.items.size(), 2);
            CHECK_EQ(res.items[0].name, "sdl2");
            CHECK(res.items[0].removing);
            CHECK_FALSE(res.items[0].conflict);
            CHECK_EQ(res.items[1].name, "sdl2-compat");
        }
    }
    SECTION("remove blocked by dependent")
    {
        pi::tests::AlpmDb db;
        db.local({.name = "wine", .version = "11.22-1"});
        db.local({.name = "winetricks", .depends = "wine"});
        db.local({.name = "unrelated"});
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);
        const std::vector<std::string> targets{"unrelated", "wine"};
        const auto res = handle->plan(pi::alpm::PlanOp::Remove, targets);
        CHECK_EQ(res.error.kind, pi::alpm::PlanErrorKind::RemoveBlocked);
        CHECK_EQ(res.error.blocked_removals, std::vector<std::string>{"wine"});
        CHECK_EQ(res.error.dependents, std::vector<std::string>{"winetricks"});
    }
    SECTION("optional targets and mutual conflict")
    {
        pi::tests::AlpmDb db;
        db.local({.name = "legacy-addon"});
        db.repo("extra", {
            {.name = "app", .download_size = 1000},
            {.name = "opt-conflict", .version = "2.0-1", .provides = "legacy-addon", .conflicts = "legacy-addon", .download_size = 2000},
            {.name = "opt-rival", .conflicts = "opt-conflict", .download_size = 500},
        });
        const auto handle = pi::alpm::Handle::open(db.config);
        REQUIRE(handle);
        const std::vector<std::string> targets{"app"};

        const auto base = handle->plan(pi::alpm::PlanOp::Install, targets);
        REQUIRE_FALSE(base.error);
        CHECK_EQ(base.download_size, 1000);
        CHECK(base.conflicts.empty());
        CHECK(base.added_optionals.empty());

        const std::vector<std::string> opt_one{"opt-conflict"};
        const auto with_opt = handle->plan(pi::alpm::PlanOp::Install, targets, opt_one);
        REQUIRE_FALSE(with_opt.error);
        CHECK_EQ(with_opt.download_size, 3000);
        REQUIRE_EQ(with_opt.conflicts.size(), 1);
        CHECK_EQ(with_opt.conflicts[0].incoming, "opt-conflict");
        CHECK_EQ(with_opt.conflicts[0].removing, "legacy-addon");
        CHECK_EQ(with_opt.added_optionals, std::vector<std::string>{"opt-conflict"});

        const std::vector<std::string> opt_both{"opt-conflict", "opt-rival"};
        const auto mutual = handle->plan(pi::alpm::PlanOp::Install, targets, opt_both);
        CHECK_EQ(mutual.error.kind, pi::alpm::PlanErrorKind::ConflictingTargets);
        CHECK_FALSE(mutual.error.pairs.empty());
    }
}

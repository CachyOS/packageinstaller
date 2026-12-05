// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/alpm.hpp"
#include "test_alpm_db.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

struct InstalledDb : pi::tests::AlpmDb {
    InstalledDb() {
        local({.name = "foo", .version = "1.0-1", .description = "The foo package",
            .url = "https://example.org/foo", .licenses = "GPL-3.0-or-later", .depends = "bar>=1", .install_size = 1024});
        local({.name = "bar", .version = "2.0-1", .depends = "glibc"});
        config.ignore_pkg = {"bar"};
    }
};

}  // namespace

TEST_CASE("vercmp")
{
    CHECK(pi::alpm::vercmp("1.0-1", "1.0-2") < 0);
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
            CHECK(pkg.upgradable);
        } else {
            CHECK(pkg.repo == pi::alpm::kLocal);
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
    const InstalledDb db;
    const auto handle = pi::alpm::Handle::open(db.config);
    REQUIRE(handle);
    const std::vector<std::string> depends{"foo", "bar>=2", "bar>=3", "nope"};
    CHECK_EQ(handle->unsatisfied(depends), std::vector<std::string>{"bar>=3", "nope"});
}

TEST_CASE("a database that cannot be opened")
{
    const auto handle = pi::alpm::Handle::open({.db_path = "relative/path", .repos = {}, .ignore_pkg = {}, .ignore_group = {}});
    REQUIRE_FALSE(handle);
    CHECK_FALSE(handle.error().context.empty());
}

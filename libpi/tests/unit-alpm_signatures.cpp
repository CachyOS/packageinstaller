// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/alpm.hpp"
#include "test_alpm_db.hpp"

#include <filesystem>
#include <string_view>

namespace {

void check_invalid_signature(const pi::Result<pi::alpm::Handle>& handle, std::string_view repo) {
    REQUIRE_FALSE(handle);
    CHECK(handle.error().context.contains(repo));
    CHECK(handle.error().context.contains(alpm_strerror(ALPM_ERR_DB_INVALID_SIG)));
}

}  // namespace

TEST_CASE("validate cached repositories with their configured SigLevel")
{
    pi::tests::AlpmDb db;
    db.repo("cached", {{.name = "sample"}});
    const auto keyring = db.root.path() / "gnupg";
    REQUIRE(std::filesystem::create_directory(keyring));
    std::filesystem::permissions(keyring, std::filesystem::perms::owner_all);

    db.config.gpg_dir = keyring.native();
    const auto open = [&](const char* policy) {
        db.config.siglevel = {policy};
        return pi::alpm::Handle::open(db.config);
    };

    SECTION("unsigned metadata inherits the global database policy")
    {
        check_invalid_signature(open("Required"), "cached");
        CHECK(open("DatabaseOptional"));
        CHECK(open("Never"));
    }
    SECTION("a repository can require signatures under a permissive default")
    {
        db.repo("strict", {{.name = "other"}});
        db.config.repo_siglevel["strict"] = {"DatabaseRequired"};
        check_invalid_signature(open("Never"), "strict");
    }
    SECTION("a repository can allow unsigned metadata without relaxing its sibling")
    {
        db.config.repo_siglevel["cached"] = {"DatabaseOptional"};
        CHECK(open("Required"));
        db.repo("inherited", {{.name = "other"}});
        check_invalid_signature(open("Required"), "inherited");
    }
    SECTION("optional checks an existing signature and Never ignores it")
    {
        REQUIRE(pi::file_utils::write_file((db.root.path() / "sync/cached.db.sig").native(), "malformed signature\n"));
        check_invalid_signature(open("DatabaseOptional"), "cached");
        db.config.repo_siglevel["cached"] = {"Never"};
        CHECK(open("Required"));
    }
}

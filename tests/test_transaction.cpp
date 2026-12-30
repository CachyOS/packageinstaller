// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_alpm_db.hpp"
#include "transaction.hpp"

#include <QGuiApplication>
#include <QSignalSpy>

using namespace Qt::StringLiterals;

TEST_CASE("only the latest preview and its chosen add-ons reach the helper") {
    int argc    = 1;
    char name[] = "test-transaction";
    char* argv[]{name, nullptr};
    QGuiApplication app(argc, argv);
    pi::tests::AlpmDb db;
    const auto& root  = db.root.path();
    const auto script = [&](const char* program, const std::string& code) {
        const auto path = root / program;
        REQUIRE(pi::file_utils::write_file(path.native(), "#!/bin/sh\n" + code + "\n"));
        std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    };
    script("pacman-conf", std::format("echo '[options]\nRootDir = {}\nDBPath = {}\n[core]'", db.config.root_dir, db.config.db_path));
    script("pkexec", "echo \"$@\"");
    std::filesystem::create_symlink("/usr/bin/tar", root / "tar");
    REQUIRE(qputenv("PATH", root.c_str()));
    db.local({.name = "old"});
    db.local({.name = "consumer", .depends = "old"});
    db.local({.name = "legacy"});
    db.local({.name = "codec"});
    db.repo("core", {
                        {.name = "app", .optdepends = "addon: Audio"},
                        {.name = "extra", .optdepends = "bonus"},
                        {.name = "bonus", .description = "Extra support"},
                        {.name = "broken", .conflicts = "app"},
                        {.name = "addon", .conflicts = "legacy"},
                        {.name = "new", .replaces = "legacy"},
                        {.name = "player", .optdepends = "codec>=2\nbonus"},
                        {.name = "codec", .version = "2-1"},
                    });
    const QList<Addon> extra{{u"extra"_s, u"Recommended companion"_s, true}};

    Transaction tx;
    QSignalSpy changed(&tx, &Transaction::stateChanged);
    REQUIRE(qputenv("CACHYOS_PI_HELPER", (root / "pkexec").c_str()));
    REQUIRE(qunsetenv("CACHYOS_PI_TEST_HELPER"));
    tx.prepare(Transaction::Install, {u"app"_s}, extra);
    REQUIRE_FALSE(tx.planError().isEmpty());
    tx.toggleOptional(u"extra"_s);
    CHECK(tx.state() == Transaction::Confirm);
    tx.cancel();
    REQUIRE(qputenv("CACHYOS_PI_TEST_HELPER", (root / "pkexec").c_str()));
    tx.prepare(Transaction::Install, {u"missing"_s});
    tx.cancel();
    tx.prepare(Transaction::Install, {u"app"_s, u"app"_s}, extra);
    REQUIRE(changed.wait());
    REQUIRE(tx.state() == Transaction::Confirm);
    REQUIRE(tx.planError().isEmpty());
    CHECK(tx.planCount() == 2);
    CHECK(tx.title() == u"Install app"_s);
    CHECK(tx.selectedOptionals() == QStringList{u"extra"_s});
    REQUIRE(tx.optionals().size() == 3);
    CHECK(tx.optionals().first().recommended);
    CHECK(tx.optionals().at(1).description == u"Audio"_s);
    CHECK(tx.optionals().at(2).description == u"Extra support"_s);
    tx.toggleOptional(u"other"_s);
    CHECK(tx.state() == Transaction::Confirm);
    tx.toggleOptional(u"bonus"_s);
    CHECK(tx.replanning());
    CHECK(tx.planCount() == 2);
    REQUIRE(changed.wait());
    CHECK(tx.planCount() == 3);
    tx.toggleOptional(u"extra"_s);
    while (tx.state() == Transaction::Planning) {
        REQUIRE(changed.wait());
    }
    CHECK(tx.planCount() == 1);
    CHECK(tx.selectedOptionals().isEmpty());
    CHECK_FALSE(std::ranges::contains(tx.optionals(), u"bonus"_s, &Addon::name));
    tx.toggleOptional(u"addon"_s);
    tx.confirm();
    CHECK(tx.state() == Transaction::Planning);
    REQUIRE(changed.wait());
    REQUIRE(tx.state() == Transaction::Confirm);
    CHECK(tx.replacements() == QStringList{u"legacy"_s});
    CHECK(tx.planCount() == 3);
    CHECK(tx.plan().last().removing);
    QSignalSpy done(&tx, &Transaction::finished);
    tx.confirm();
    REQUIRE(done.wait());
    CHECK(tx.success());
    const auto install = tx.log()->index(1, 0).data().toString();
    CHECK(install.contains(u"replace install legacy -- "_s));
    CHECK(install.endsWith(u" -- app addon"_s));
    CHECK(tx.lastLine().endsWith(u" mark-dependencies addon"_s));
    tx.dismiss();

    // An explicitly requested package keeps its install reason even when offered by another target.
    tx.prepare(Transaction::Install, {u"extra"_s, u"bonus"_s});
    REQUIRE(changed.wait());
    tx.confirm();
    REQUIRE(done.wait());
    CHECK(tx.success());
    CHECK(tx.lastLine().endsWith(u" install extra bonus"_s));
    tx.dismiss();

    // Upgrading an existing optional package must not demote it.
    tx.prepare(Transaction::Install, {u"player"_s});
    REQUIRE(changed.wait());
    tx.toggleOptional(u"codec"_s);
    REQUIRE(changed.wait());
    tx.toggleOptional(u"bonus"_s);
    REQUIRE(changed.wait());
    tx.confirm();
    REQUIRE(done.wait());
    CHECK(tx.success());
    CHECK(tx.log()->index(1, 0).data().toString().endsWith(u" install player codec bonus"_s));
    CHECK(tx.lastLine().endsWith(u" mark-dependencies bonus"_s));
    tx.dismiss();

    for (const auto& verb : {u"install"_s, u"mark-dependencies"_s}) {
        script("pkexec", "echo \"$@\"\nif [ \"$2\" = " + verb.toStdString() + " ]; then exit 126; fi");
        tx.prepare(Transaction::Install, {u"extra"_s});
        REQUIRE(changed.wait());
        tx.toggleOptional(u"bonus"_s);
        REQUIRE(changed.wait());
        tx.confirm();
        REQUIRE(done.wait());
        CHECK_FALSE(tx.success());
        if (verb == u"install"_s) {
            CHECK(tx.lastLine().endsWith(u" install extra bonus"_s));
            CHECK(tx.failureReason().contains(u"Nothing was changed"_s));
        } else {
            CHECK(tx.lastLine().endsWith(u" mark-dependencies bonus"_s));
            CHECK(tx.failureReason().contains(u"Packages were installed"_s));
        }
        tx.dismiss();
    }
    script("pkexec", "echo \"$@\"");
    tx.prepare(Transaction::Install, {u"app"_s}, {{u"broken"_s, {}, true}});
    REQUIRE(changed.wait());
    CHECK_FALSE(tx.planError().isEmpty());
    tx.toggleOptional(u"broken"_s);
    REQUIRE(changed.wait());
    CHECK(tx.planError().isEmpty());
    CHECK(std::ranges::contains(tx.optionals(), u"addon"_s, &Addon::name));
    tx.cancel();
    tx.prepare(Transaction::Remove, {u"old"_s, u"legacy"_s});
    REQUIRE(changed.wait());
    CHECK(tx.planError().startsWith(u"old cannot be removed"_s));
    CHECK(tx.planError().contains(u"Needed by: consumer"_s));
    tx.cancel();
    tx.prepare(Transaction::Upgrade, {});
    REQUIRE(changed.wait());
    CHECK(tx.optionals().isEmpty());
    CHECK(tx.replacements() == QStringList{u"legacy"_s});
    tx.confirm();
    REQUIRE(done.wait());
    CHECK((tx.lastLine().endsWith(u"replace upgrade legacy -- new codec --"_s) || tx.lastLine().endsWith(u"replace upgrade legacy -- codec new --"_s)));
}

// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_alpm_db.hpp"
#include "transaction.hpp"

#include <QGuiApplication>
#include <QSignalSpy>

using namespace Qt::StringLiterals;

TEST_CASE("pacman redraws use the total across parallel transfers") {
    PacmanOutput out;
    CHECK(out.feed(u"\x1b[?25l\x1b[1;34m::\x1b[0;1m Synchronizing package databases...\r\n") == u":: Synchronizing package databases...\n");
    CHECK(out.phase == PacmanOutput::Refresh);
    out.feed(u" core    1 MiB  [##--]  50%\r");
    CHECK(out.percent == -1);
    out.feed(u"\x1b[1F core is up to date\x1b[K\x1b[1E:: Starting full system upgrade...\r\n");
    CHECK(out.phase == PacmanOutput::Prepare);
    out.feed(u":: Retrieving packages...\r\n Total ( 0/12)  0.0 B  [----]   0%\r\r\n");
    CHECK(out.phase == PacmanOutput::Download);
    CHECK(out.percent == 0);
    CHECK(out.feed(u"\x1b[3F package  99 MiB  [###-]  99%\r\x1b[2").isEmpty());
    CHECK(out.percent == 0);
    CHECK(out.feed(u"E Total ( 1/12)   42 MiB  [--\x1b[1;33").isEmpty());
    CHECK(out.feed(u"mC\x1b[m o ]  42%\r") == u"Total ( 1/12) 42 MiB\r");
    CHECK(out.percent == 42);
    out.feed(u" package  100 MiB [####] 100%\r");
    CHECK(out.percent == 42);
    out.feed(u" Total (12/12) 100 MiB [####] 100%\r\r\n");
    CHECK(out.percent == 100);
    out.feed(u"( 1/12) checking package integrity [#---]  27%\r");
    CHECK(out.phase == PacmanOutput::Integrity);
    CHECK(out.percent == 27);
}

TEST_CASE("NoProgressBar and unknown output keep the bar indeterminate") {
    PacmanOutput out;
    out.feed(u":: Retrieving packages...\n pkg downloading...\n");
    CHECK(out.phase == PacmanOutput::Download);
    CHECK(out.percent == -1);
    out.feed(u"checking keyring...\nchecking package integrity...\n");
    CHECK(out.phase == PacmanOutput::Unknown);
    out.feed(u":: Processing package changes...\nupgrading pkg...\n");
    CHECK(out.phase == PacmanOutput::Install);
    CHECK(out.percent == -1);
    out.feed(u":: Unknown stage...\n(1/0) invalid [###] 100%\r");
    CHECK(out.phase == PacmanOutput::Unknown);
    CHECK(out.percent == -1);
}

TEST_CASE("a single download, package operations and hooks each have their own scale") {
    PacmanOutput out;
    out.feed(u":: Retrieving packages...\n pkg 2 MiB [##--] 50%\r");
    CHECK(out.percent == 50);
    out.feed(u":: Running pre-transaction hooks...\r\n(1/1) Before\n");
    CHECK(out.phase == PacmanOutput::PreHooks);
    CHECK(out.percent == 0);
    out.feed(u":: Processing package changes...\n(1/1) removing old [####] 100%\r\n");
    CHECK(out.phase == PacmanOutput::Remove);
    CHECK(out.percent == 100);
    out.feed(u"(1/4) upgrading one [####] 100%\r\n(2/4) installing two [##--] 50%\r");
    CHECK(out.phase == PacmanOutput::Install);
    CHECK(out.percent == 37);
    out.feed(u"(4/4) upgrading four [####] 100%\r\n:: Running post-transaction hooks...\n");
    CHECK(out.phase == PacmanOutput::PostHooks);
    CHECK(out.percent == -1);
    out.feed(u"( 3/10) Rebuilding initramfs...\n");
    CHECK(out.percent == 20);
    out.feed(u"(0/0) invalid\nscript output 100%\n");
    CHECK(out.percent == 20);
    out.feed(u"(10/10) Last hook\n");
    CHECK(out.percent == 90);
}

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
    REQUIRE(qputenv("CACHYOS_PI_HELPER", (root / "missing").c_str()));
    tx.prepare(Transaction::Install, {u"app"_s}, extra);
    REQUIRE_FALSE(tx.planError().isEmpty());
    tx.toggleOptional(u"extra"_s);
    CHECK(tx.state() == Transaction::Confirm);
    tx.cancel();
    REQUIRE(qputenv("CACHYOS_PI_HELPER", (root / "pkexec").c_str()));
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
    tx.dismiss();

    // Both output streams go to the terminal, but stdin must still be /dev/null.
    script("pkexec", R"(
        [ -t 1 ] && [ -t 2 ] && [ ! -t 0 ] || exit 127
        echo 'cachyos-pi-helper: running pacman -Syu' >&2
        echo ':: Processing package changes...'
        printf '(2/4) upgrading test [##--] 50%%\r'
        printf '\033[31merror: failed\033[0m' >&2
        exit 126
    )");
    tx.prepare(Transaction::Upgrade, {});
    REQUIRE(changed.wait());
    QSignalSpy progress(&tx, &Transaction::progressChanged);
    tx.confirm();
    REQUIRE(done.wait());
    CHECK_FALSE(tx.success());
    CHECK(tx.failureReason().isEmpty());
    CHECK_FALSE(progress.isEmpty());
    CHECK(tx.progress() == 37);
    CHECK(tx.progressLabel() == u"Installing packages"_s);
    CHECK(tx.log()->index(2, 0).data().toString() == u"error: failed"_s);
    tx.dismiss();
    tx.prepare(Transaction::Install, {u"app"_s});
    CHECK(tx.progress() == -1);
    CHECK(tx.progressLabel().isEmpty());
    REQUIRE(changed.wait());
    tx.cancel();
}

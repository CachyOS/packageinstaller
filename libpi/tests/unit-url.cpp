// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"
#include "pi/url.hpp"

using namespace std::string_view_literals;

TEST_CASE("the default AUR address is valid")
{
    const auto normalized = pi::utils::normalized_aur_address(pi::utils::kDefaultAurAddress);
    REQUIRE(normalized);
    CHECK_EQ(*normalized, pi::utils::kDefaultAurAddress);
}

TEST_CASE("aur addresses are normalized")
{
    using pi::utils::normalized_aur_address;
    CHECK_EQ(normalized_aur_address("https://vaur.butterfly.so"), "https://vaur.butterfly.so");
    CHECK_EQ(normalized_aur_address("https://vaur.butterfly.so/"), "https://vaur.butterfly.so");
    CHECK_EQ(normalized_aur_address("HTTPS://AUR.ArchLinux.ORG/"), "https://aur.archlinux.org");
    CHECK_EQ(normalized_aur_address("https://mirror.local:8443"), "https://mirror.local:8443");
    CHECK_EQ(normalized_aur_address("https://192.168.1.5:8080"), "https://192.168.1.5:8080");
    CHECK_EQ(normalized_aur_address("https://[fd00::1]/"), "https://[fd00::1]");
    CHECK_EQ(normalized_aur_address("https://[fd00::1]:8443"), "https://[fd00::1]:8443");
}

TEST_CASE("aur addresses are rejected")
{
    using pi::utils::normalized_aur_address;
    // http and other schemes are not enough
    CHECK_FALSE(normalized_aur_address("http://aur.archlinux.org"));
    CHECK_FALSE(normalized_aur_address("git://aur.archlinux.org"));
    CHECK_FALSE(normalized_aur_address("aur.archlinux.org"));
    CHECK_FALSE(normalized_aur_address({}));
    // no user names or passwords
    CHECK_FALSE(normalized_aur_address("https://user@aur.archlinux.org"));
    CHECK_FALSE(normalized_aur_address("https://user:secret@aur.archlinux.org"));
    // no query or fragment
    CHECK_FALSE(normalized_aur_address("https://aur.archlinux.org/?x=1"));
    CHECK_FALSE(normalized_aur_address("https://aur.archlinux.org/#top"));
    // no path beyond "/"
    CHECK_FALSE(normalized_aur_address("https://aur.archlinux.org/rpc"));
    // nothing to connect to
    CHECK_FALSE(normalized_aur_address("https://"));
    CHECK_FALSE(normalized_aur_address("https:///"));
    CHECK_FALSE(normalized_aur_address("https://:443"));
    CHECK_FALSE(normalized_aur_address("https://aur.archlinux.org:"));
    CHECK_FALSE(normalized_aur_address("https://aur.archlinux.org:https"));
    // characters no host name has
    CHECK_FALSE(normalized_aur_address("https://aur.arch linux.org"));
    CHECK_FALSE(normalized_aur_address("https://aur.archlinux.org\\x"));
    CHECK_FALSE(normalized_aur_address("https://aur.archlinux.org\nx"));
    CHECK_FALSE(normalized_aur_address("https://%61ur.archlinux.org"));
    CHECK_FALSE(normalized_aur_address("https://[]"));
    CHECK_FALSE(normalized_aur_address("https://[fd00::1"));
    CHECK_FALSE(normalized_aur_address("https://[fd00::1]x"));
}

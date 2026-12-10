// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"

#include "pi/cctype_wrapper.hpp"

#include <optional>

using pi::utils::simple_escape;

static_assert(simple_escape('n') == '\n' && simple_escape('\\') == '\\' && simple_escape('?') == '?');
static_assert(simple_escape('x') == std::nullopt && simple_escape('0') == std::nullopt);

TEST_CASE("simple_escape")
{
    CHECK_EQ(simple_escape('a'), std::optional{'\a'});
    CHECK_EQ(simple_escape('b'), std::optional{'\b'});
    CHECK_EQ(simple_escape('f'), std::optional{'\f'});
    CHECK_EQ(simple_escape('r'), std::optional{'\r'});
    CHECK_EQ(simple_escape('t'), std::optional{'\t'});
    CHECK_EQ(simple_escape('v'), std::optional{'\v'});
    CHECK_EQ(simple_escape('"'), std::optional{'"'});
    CHECK_EQ(simple_escape('\''), std::optional{'\''});
    CHECK_FALSE(simple_escape('N'));
    CHECK_FALSE(simple_escape('e'));
    CHECK_FALSE(simple_escape('\0'));
    CHECK_FALSE(simple_escape('\n'));
    CHECK_FALSE(simple_escape(static_cast<char>(0xFF)));
}

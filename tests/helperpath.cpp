// SPDX-License-Identifier: GPL-3.0-or-later
#include "transaction.hpp"

using Qt::StringLiterals::operator""_s;

QString Transaction::helperPath() {
    return qEnvironmentVariable("CACHYOS_PI_TEST_HELPER", u"/missing"_s);
}

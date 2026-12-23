/**
 * \file lib/src/infrastructure/vips_start/vips_start.cpp
 * \brief startVips().
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "infrastructure/vips_start/vips_start.hpp"

#include <vips/vips.h>

namespace Platemaker::Infrastructure {

void startVips()
{
    // A static's initialiser runs once, and every other thread waits for it.
    [[maybe_unused]] static const bool started = [] {
        const bool ok = VIPS_INIT("platemaker") == 0;
        // GCOVR_EXCL_START: VIPS_INIT fails only on a broken install
        if (!ok)
            vips_error_clear();
        // GCOVR_EXCL_STOP
        return ok;
    }();
}

} // namespace Platemaker::Infrastructure

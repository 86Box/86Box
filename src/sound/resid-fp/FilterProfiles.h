// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef RESIDFP_FILTER_PROFILES_H
#define RESIDFP_FILTER_PROFILES_H

#include "residfp/residfp_defs.h"
#include <cstdint>

namespace reSIDfp
{

struct FilterProfile6581
{
    double mobility;
    double snakeScale;
    uint16_t gate[256];
};

struct FilterProfile8580
{
    // Effective widths in units of one sixteenth of the bit-0 FET width.
    uint16_t width[17];
};

const FilterProfile6581* profile6581(FilterProfile profile);
const FilterProfile8580* profile8580(FilterProfile profile);

} // namespace reSIDfp
#endif

// Gearbox6 OS — public PIM file codecs.
#pragma once
#include "gbx/Applications/PocketPim/PimCalendarCodec.hpp"
#include "gbx/Applications/PocketPim/PimContactCodec.hpp"
#include "gbx/Applications/PocketPim/PimTextCodec.hpp"

namespace gbx::apps::pocket_pim
{
struct PimFormatCodec : codec::ContactCodec, codec::CalendarCodec, codec::TextCodec
{
};
} // namespace gbx::apps::pocket_pim

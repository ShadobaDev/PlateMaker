/**
 * \file lib/src/infrastructure/vips_start/vips_start.hpp
 * \brief The one place the library starts libvips — internal.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef PLATEMAKER_INFRASTRUCTURE_VIPS_START_VIPS_START_HPP
#define PLATEMAKER_INFRASTRUCTURE_VIPS_START_VIPS_START_HPP

namespace Platemaker::Infrastructure {

/**
 * \brief Starts libvips unless a call already has; returns once it is ready, on whichever thread.
 *
 * Called wherever the library makes its first image: from a file, an SVG, pixels or nothing. A consumer has no libvips
 * headers to start it with, and its first calls may come from several threads at once, while libvips forbids starting
 * it from two: the second is told it is ready while the first still registers its types, and crashes. Nor is a loader
 * left to start it, as some do, for the same reason.
 *
 * A failure (a broken install) is not reported here: the libvips call that follows fails and says so.
 */
void startVips();

} // namespace Platemaker::Infrastructure

#endif // PLATEMAKER_INFRASTRUCTURE_VIPS_START_VIPS_START_HPP

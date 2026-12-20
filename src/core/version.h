/*
 * RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
 * Copyright (C) 2026 Daniel Jameson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * The firmware's version and copyright, shown on the display (core/ui.c) and the debug console. The version is
 * MAJOR.MINOR.PATCH (semver); a release is tagged v<RMFE_VERSION> on GitHub. CMakeLists.txt reads it from here, and
 * also puts it in the image's IMAGE_DEF, for the boot ROM to choose between the flash's two slots, as major MAJOR,
 * minor MINOR * 1000 + PATCH: so MINOR is at most 65 and PATCH at most 999 (core/fw_image.h).
 */
#ifndef RMFE_CORE_VERSION_H
#define RMFE_CORE_VERSION_H

#define RMFE_VERSION   "1.6.3"
#define RMFE_YEARS     "2026"
#define RMFE_AUTHOR    "Daniel Jameson"
#define RMFE_LICENCE   "GPL-3.0-or-later"
#define RMFE_COPYRIGHT "(C) " RMFE_YEARS " " RMFE_AUTHOR

#endif

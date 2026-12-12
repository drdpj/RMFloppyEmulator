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
 * Test-only: marks a test that reads testdata/ (RM ROMs, real disc images: docs/testing.md section 5).
 * Call RMFE_NEEDS_TESTDATA() before reading the data.
 *
 * On the PC it does nothing, and missing data fails the test (docs/testing.md rule 7). The Pico 2 build
 * of the tests (tests/pico/, RMFE_TEST_ON_TARGET) has no testdata/, so there the test stops and Unity
 * reports it as IGNORE with RMFE_NEEDS_TESTDATA_MSG, by name. tests/pico/run_on_target.py lists every
 * such test and fails on any other IGNORE, so nothing is skipped silently.
 *
 * GitHub's CI can never have testdata/: it builds with RMFE_WITHOUT_TESTDATA (a CMake option, off unless asked
 * for), so these tests report IGNORE with RMFE_WITHOUT_TESTDATA_MSG, and .github/workflows/firmware.yml fails on
 * any other IGNORE.
 *
 * RMFE_PC_ONLY() marks a test of a whole synthetic disc (support/synth_disc.h): an HFE of one is about 1 MB, more
 * than the Pico 2 has, so there it reports IGNORE with RMFE_PC_ONLY_MSG, which run_on_target.py also lists by name.
 * The test runs on the PC and in CI.
 */
#ifndef RMFE_TESTS_TESTDATA_H
#define RMFE_TESTS_TESTDATA_H

#include "unity.h"

#define RMFE_NEEDS_TESTDATA_MSG   "needs testdata/: not run on the target"
#define RMFE_WITHOUT_TESTDATA_MSG "needs testdata/: this build has none (RMFE_WITHOUT_TESTDATA)"

#define RMFE_PC_ONLY_MSG "a whole synthetic disc: too big for the target, run on the PC"

#ifdef RMFE_TEST_ON_TARGET
#define RMFE_PC_ONLY() TEST_IGNORE_MESSAGE(RMFE_PC_ONLY_MSG)
#else
#define RMFE_PC_ONLY() ((void)0)
#endif

#ifdef RMFE_TEST_ON_TARGET
#define RMFE_NEEDS_TESTDATA() TEST_IGNORE_MESSAGE(RMFE_NEEDS_TESTDATA_MSG)
#elif defined(RMFE_WITHOUT_TESTDATA)
#define RMFE_NEEDS_TESTDATA() TEST_IGNORE_MESSAGE(RMFE_WITHOUT_TESTDATA_MSG)
#else
#define RMFE_NEEDS_TESTDATA() ((void)0)
#endif

#endif

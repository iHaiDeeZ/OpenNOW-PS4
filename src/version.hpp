// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#if defined(OPENNOW_PS4) && defined(OPENNOW_PS4_VERSION)
// The package version (ps4/CMakeLists.txt, from ps4/build.sh's OPENNOW_VERSION), e.g. "00.15".
#define OPENNOW_VERSION OPENNOW_PS4_VERSION
#else
#define OPENNOW_VERSION "00.003.001"
#endif

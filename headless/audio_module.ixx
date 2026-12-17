// SPDX-License-Identifier: GPL-3.0-or-later
// ProsperoEden's audio_core module interface: audio.cpp is compiled as a module unit of it, and
// that keeps Eden's imported headers (common.*) out of the global module fragment of audio_core's
// other units.
export module audio_core;

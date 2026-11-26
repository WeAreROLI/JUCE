/*
  ==============================================================================

   This file is part of the JUCE framework.
   Copyright (c) Raw Material Software Limited

   JUCE is an open source framework subject to commercial or open source
   licensing.

   By downloading, installing, or using the JUCE framework, or combining the
   JUCE framework with any other source code, object code, content or any other
   copyrightable work, you agree to the terms of the JUCE End User Licence
   Agreement, and all incorporated terms including the JUCE Privacy Policy and
   the JUCE Website Terms of Service, as applicable, which will bind you. If you
   do not agree to the terms of these agreements, we will not license the JUCE
   framework to you, and you must discontinue the installation or download
   process and cease use of the JUCE framework.

   JUCE End User Licence Agreement: https://juce.com/legal/juce-9-licence/
   JUCE Privacy Policy: https://juce.com/juce-privacy-policy
   JUCE Website Terms of Service: https://juce.com/juce-website-terms-of-service/

   Or:

   You may also use this code under the terms of the AGPLv3:
   https://www.gnu.org/licenses/agpl-3.0.en.html

   THE JUCE FRAMEWORK IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL
   WARRANTIES, WHETHER EXPRESSED OR IMPLIED, INCLUDING WARRANTY OF
   MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE, ARE DISCLAIMED.

  ==============================================================================
*/

#include <juce_core/system/juce_CompilerWarnings.h>

#ifndef JUCE_USE_OGGVORBIS
 #define JUCE_USE_OGGVORBIS 1
#endif

#if JUCE_USE_OGGVORBIS && (JUCE_INCLUDE_OGGVORBIS_CODE || ! defined (JUCE_INCLUDE_OGGVORBIS_CODE))

JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wcast-align",
                                     "-Wconversion",
                                     "-Wdeprecated-declarations",
                                     "-Wfloat-conversion",
                                     "-Wfloat-equal",
                                     "-Wmaybe-uninitialized",
                                     "-Wmisleading-indentation",
                                     "-Wmissing-prototypes",
                                     "-Wredundant-decls",
                                     "-Wshadow",
                                     "-Wsign-conversion",
                                     "-Wstrict-prototypes",
                                     "-Wswitch-default",
                                     "-Wswitch-enum",
                                     "-Wunused-but-set-variable",
                                     "-Wunused-variable")
JUCE_BEGIN_IGNORE_WARNINGS_MSVC (4005 4101 4267 4127 4244 4100 4701 4702 4013 4133 4206 4305 4189 4706 4995 4996 4365 4456 4457 4459 6297 6011 6001 6308 6255 6386 6385 6246 6387 6263 6262 28182)
JUCE_BEGIN_NO_SANITIZE ("undefined")

#include "juce_audio_formats/codecs/vorbis/lib/analysis.c"
#include "juce_audio_formats/codecs/vorbis/lib/bitrate.c"
#include "juce_audio_formats/codecs/vorbis/lib/block.c"
#include "juce_audio_formats/codecs/vorbis/lib/codebook.c"
#include "juce_audio_formats/codecs/vorbis/lib/envelope.c"
#include "juce_audio_formats/codecs/vorbis/lib/floor0.c"
#include "juce_audio_formats/codecs/vorbis/lib/floor1.c"
#include "juce_audio_formats/codecs/vorbis/lib/info.c"
#include "juce_audio_formats/codecs/vorbis/lib/lookup.c"
#include "juce_audio_formats/codecs/vorbis/lib/lpc.c"
#include "juce_audio_formats/codecs/vorbis/lib/lsp.c"
#include "juce_audio_formats/codecs/vorbis/lib/mapping0.c"
#include "juce_audio_formats/codecs/vorbis/lib/mdct.c"

// psy.c has its own copy of the table that floor1.c defines
#define FLOOR1_fromdB_LOOKUP dedup_FLOOR1_fromdB_LOOKUP
#include "juce_audio_formats/codecs/vorbis/lib/psy.c"
#undef FLOOR1_fromdB_LOOKUP

#include "juce_audio_formats/codecs/vorbis/lib/registry.c"
#include "juce_audio_formats/codecs/vorbis/lib/res0.c"

// sharedbook.c has its own copy of the function that codebook.c defines
#define bitreverse dedup_bitreverse
#include "juce_audio_formats/codecs/vorbis/lib/sharedbook.c"
#undef bitreverse

#include "juce_audio_formats/codecs/vorbis/lib/smallft.c"
#include "juce_audio_formats/codecs/vorbis/lib/synthesis.c"
#include "juce_audio_formats/codecs/vorbis/lib/vorbisenc.c"
#include "juce_audio_formats/codecs/vorbis/lib/vorbisfile.c"
#include "juce_audio_formats/codecs/vorbis/lib/window.c"

JUCE_END_NO_SANITIZE
JUCE_END_IGNORE_WARNINGS_MSVC
JUCE_END_IGNORE_WARNINGS_GCC_LIKE

#else
// To get around 'empty translation unit' errors and 'has no symbols' warnings emitted by libtool
void juce_audioFormatsVorbisPlaceholder (void);
void juce_audioFormatsVorbisPlaceholder (void) {}
#endif

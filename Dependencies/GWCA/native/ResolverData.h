#pragma once

#include <array>

#include "Internal.h"

namespace GW::Internal::ResolverData {
    // Context resolvers select the absolute operand of the nearby
    // `cmp dword ptr [context], 0`. Ghidra comparison of builds 38848 and 38869
    // confirmed these relationships while PreGameContext's former forward
    // write operand moved from +0x34 to +0x32.
    inline constexpr std::array kAssertions = {
        AssertionResolver{"GameplayContext", "GmContext.cpp", "!s_context", 0, -9, ResolverConfidence::ConfirmedCurrent},
        AssertionResolver{"PreGameContext", "UiPregame.cpp", "!s_scene", 0, -0x0c, ResolverConfidence::ConfirmedCurrent},
        AssertionResolver{"FrameArray", "\\Code\\Engine\\Frame\\FrMsg.cpp", "frame", 0, -0x14, ResolverConfidence::ConfirmedCurrent},
    };

    inline constexpr char kAvailableCharsPattern[] = "\x8b\x35\x00\x00\x00\x00\x57\x69\xf8\x84\x00\x00\x00";
    inline constexpr char kAvailableCharsMask[] = "xx????xxxxxxx";
    inline constexpr char kSendFramePattern[] = "\x83\xc1\xdc\xe8";
    inline constexpr char kSendFrameMask[] = "xxxx";
    inline constexpr char kSendUIMessagePattern[] = "\x68\xde\x00\x00\x10\xe8";
    inline constexpr char kSendUIMessageMask[] = "xxxxxx";
    inline constexpr char kStoCHandlerLookupPattern[] =
        "\x75\x04\x33\xc0\x5d\xc3\x8b\x41\x08\xa8\x01\x75";
    inline constexpr char kStoCHandlerLookupMask[] = "xxxxxxxxxxxx";

    inline constexpr std::array kPatterns = {
        PatternResolver{"AvailableChars", kAvailableCharsPattern, kAvailableCharsMask, 2, 0, ResolverConfidence::ConfirmedCurrent},
        PatternResolver{"SendFrameUIMessage", kSendFramePattern, kSendFrameMask, 3, 0, ResolverConfidence::ConfirmedCurrent},
        PatternResolver{"SendUIMessage", kSendUIMessagePattern, kSendUIMessageMask, 5, 0, ResolverConfidence::ConfirmedCurrent},
        PatternResolver{"StoCHandlerLookup", kStoCHandlerLookupPattern, kStoCHandlerLookupMask, -0xb, 0,
            ResolverConfidence::ConfirmedCurrent},
    };
}

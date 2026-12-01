#pragma once

namespace phoenix::platform
{

inline constexpr unsigned int kAnchorSearchBytes = 128;
inline constexpr unsigned int kFlowStubCallOffset = 6;
inline constexpr unsigned int kFlowReadCallOffset = 21;
inline constexpr unsigned int kStubReadCallOffset = 10;

inline constexpr char kAccessFlowSignature[] = "48 89 F1 4C 89 F2 E8 ?? ?? ?? ?? 84 C0 74 ?? "
                                               "48 89 F1 4C 89 F2 E8 ?? ?? ?? ?? A8 01 74 ??";
inline constexpr char kAccessReadSignature[] =
    "?? ?? ?? 53 48 83 EC ?? 48 8D 6C 24 ?? 48 C7 45 00 FE FF FF FF";
inline constexpr char kAccessStubSignature[] =
    "48 83 EC ?? 83 79 78 03 75 ?? E8 ?? ?? ?? ?? 3C 02 0F 95 C0";
inline constexpr char kAnchorReferenceSignature[] =
    "48 8D 0D ?? ?? ?? ?? BA 1B 00 00 00 41 B8 ?? ?? ?? ?? 45 31 C9";
inline constexpr char kOriginalEntrySignature[] = "55 56 57";
inline constexpr char kAccessAnchor[] = "desktop_access_gate_blocked";

} // namespace phoenix::platform

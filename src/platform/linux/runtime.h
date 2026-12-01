#pragma once

#include <cstddef>
#include <phoenix/api.h>

namespace phoenix::platform
{

inline constexpr unsigned int kAnchorSearchBytes = 128;
inline constexpr unsigned int kFlowStubCallOffset = 6;
inline constexpr unsigned int kFlowReadCallOffset = 21;
inline constexpr unsigned int kStubReadCallOffset = 7;

inline constexpr char kAccessFlowSignature[] = "48 89 E6 4C 89 F7 E8 ?? ?? ?? ?? 84 C0 74 ?? "
                                               "48 89 E6 4C 89 F7 E8 ?? ?? ?? ?? A8 01 74 ??";
inline constexpr char kAccessReadSignature[] =
    "41 57 41 56 53 48 83 EC 40 48 89 F3 49 89 FE 48 89 F7 FF 15 ?? ?? ?? ??";
inline constexpr char kAccessStubSignature[] =
    "83 7F 78 03 75 ?? 50 E8 ?? ?? ?? ?? 3C 02 0F 95 C0 48 83 C4 08 C3";
inline constexpr char kAnchorReferenceSignature[] = "48 8D 3D ?? ?? ?? ?? 6A 1B 5E 6A ?? 5A 31 C9";
inline constexpr char kAccessAnchor[] = "desktop_access_gate_blocked";

struct ImageSegment {
    unsigned char *begin;
    std::size_t size;
    unsigned int flags;
};

struct ImageView {
    ImageSegment segments[16];
    unsigned int count;
};

bool read_image_view(ImageView *image) noexcept;
void set_startup_context(char **environment) noexcept;
bool range_has_flags(const ImageView &image, const void *address, std::size_t size,
                     unsigned int flags) noexcept;
phoenix_status find_access_gate(const ImageView &image, unsigned char **target) noexcept;

} // namespace phoenix::platform

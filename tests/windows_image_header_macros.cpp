#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <type_traits>
#include <windows.h>
#ifdef _MSC_VER
// A consumer must see identical DLL linkage on both declarations of
// each friend factory, including when the public declaration comes first.
#pragma warning(error: 4273)
#endif
#ifndef small
#define small char
#endif
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
using WindowsSmall = small;
#include <iiGUI/Image.h>
#include <iiGUI/ImageModel.h>
#include <iiGUI/AvatarModel.h>
#include <iiGUI/NativeImageView.h>
#include <iiGUI/NativeAvatarView.h>
#include <iiGUI/SliderModel.h>
#include <iiGUI/CardModel.h>
#include <iiGUI/MobileTabPainter.h>
#if !defined(min) || !defined(max) || !defined(small)
#error "iiGUI image headers must preserve the consuming application's macros"
#endif

namespace {
static_assert(std::is_same_v<small, WindowsSmall>);
using ImageResult = ii::core::Result<std::shared_ptr<const ii::gui::RasterImage>>;
using RgbaFactory = ImageResult (*)(std::uint32_t, std::uint32_t, std::vector<std::uint8_t>);
using BudgetFactory = ImageResult (*)(std::uint32_t, std::uint32_t, std::vector<std::uint8_t>, ii::gui::ImageBudget);
}

// Actually link and exercise both public overloads and the device factory.
// The DLL owns the raster; the consumer retains a copy after the result releases it.
int main() {
    const RgbaFactory ordinary = &ii::gui::rgba_image;
    const RgbaFactory device = &ii::gui::device_rgba_image;
    const BudgetFactory bounded = &ii::gui::rgba_image;
    const std::vector<std::uint8_t> pixels{1, 2, 3, 255, 4, 5, 6, 128};
    const auto matches = [&](ImageResult image) {
        if (!image || !*image) return false;
        auto retained = *image;
        image->reset();
        return retained->width() == 2 && retained->height() == 1 &&
               std::ranges::equal(retained->rgba(), pixels);
    };
    if (!matches(ordinary(2, 1, pixels))) return 1;
    if (!matches(device(2, 1, pixels))) return 2;
    if (!matches(bounded(2, 1, pixels, ii::gui::ImageBudget{2}))) return 3;
    if (bounded(2, 1, pixels, ii::gui::ImageBudget{1})) return 4;
    if (ordinary(2, 1, {1, 2, 3, 4}) || device(0, 0, {})) return 5;
    return 0;
}

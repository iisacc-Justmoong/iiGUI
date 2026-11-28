#pragma once
#include <iiGUI/Graphics.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace ii::gui::detail {
// Compose straight-alpha RGBA on a premultiplied BGRA native icon. All memory
// is borrowed, only the destination is changed, and no OS state is accessed.
// Normalized bounds use top-left coordinates and are validated before writing.
[[nodiscard]] inline bool composite_indicator_overlay(
    std::span<std::uint8_t> destination, unsigned width, unsigned height,
    std::span<const std::uint8_t> source, unsigned sourceWidth, unsigned sourceHeight, Rect bounds) noexcept {
    if(!width || !height || !sourceWidth || !sourceHeight || width>8192 || height>8192 ||
       sourceWidth>8192 || sourceHeight>8192 || destination.size()!=std::uint64_t(width)*height*4 ||
       source.size()!=std::uint64_t(sourceWidth)*sourceHeight*4 ||
       !std::isfinite(bounds.x) || !std::isfinite(bounds.y) || !std::isfinite(bounds.width) || !std::isfinite(bounds.height) ||
       bounds.x<0 || bounds.y<0 || bounds.width<=0 || bounds.height<=0 ||
       bounds.x+bounds.width>1 || bounds.y+bounds.height>1)return false;
    const auto left=static_cast<unsigned>(std::floor(bounds.x*width));
    const auto top=static_cast<unsigned>(std::floor(bounds.y*height));
    const auto right=std::min(width,static_cast<unsigned>(std::ceil((bounds.x+bounds.width)*width)));
    const auto bottom=std::min(height,static_cast<unsigned>(std::ceil((bounds.y+bounds.height)*height)));
    for(auto y=top;y<bottom;++y)for(auto x=left;x<right;++x){
        const auto u=std::clamp(((x+.5)/width-bounds.x)/bounds.width,0.0,0.999999999);
        const auto v=std::clamp(((y+.5)/height-bounds.y)/bounds.height,0.0,0.999999999);
        const auto src=(std::size_t(v*sourceHeight)*sourceWidth+std::size_t(u*sourceWidth))*4;
        const auto dst=(std::size_t(y)*width+x)*4;
        const auto alpha=unsigned(source[src+3]), inverse=255-alpha;
        for(unsigned c=0;c<3;++c)
            destination[dst+c]=static_cast<std::uint8_t>((unsigned(source[src+2-c])*alpha+unsigned(destination[dst+c])*inverse+127)/255);
        destination[dst+3]=static_cast<std::uint8_t>(alpha+(unsigned(destination[dst+3])*inverse+127)/255);
    }
    return true;
}
}

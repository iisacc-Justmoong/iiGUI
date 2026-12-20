#pragma once

#include <iiGUI/NativeWidgets.h>
#include <iiSDKCore/Core/Text/Utf8.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace ii::gui {

// The center translates all four boundaries. The remaining values are
// ordered signed offsets in degrees from that center, including across 0°.
enum class ColorRangePart { center, outer_start, inner_start, inner_end, outer_end };

// Caller-owned presentation and range data. The spectrum is immutable and
// shared; colors are supplied by the consuming design system as encoded sRGB.
struct ColorRangeConfiguration final {
    double center=0,outer_start=-60,inner_start=-30,inner_end=30,outer_end=60;
    double width=320,height=22,inset=8,track_height=8,marker_width=2,inner_height=18;
    bool enabled=true;
    WidgetColor marker{1,1,1,1},focus{0,0,0,1},track{0,0,0,1};
    std::string accessibility_name="Color range";
    std::shared_ptr<const RasterImage> spectrum;
    friend bool operator==(const ColorRangeConfiguration&,const ColorRangeConfiguration&)=default;
};

// A deterministic, document-independent circular range. Callers serialize
// mutation and provide actual allocated width; no OS or global state is read.
class ColorRangeModel final {
  public:
    // Reject malformed settings atomically, including unordered boundaries,
    // non-finite values, malformed labels, colors and inconsistent geometry.
    [[nodiscard]] static bool validate(const ColorRangeConfiguration& value) noexcept {
        const auto range=[](double n,double lo,double hi) {return std::isfinite(n)&&n>=lo&&n<=hi;};
        const auto color=[&](const WidgetColor& c) {
            return range(c.red,0,1)&&range(c.green,0,1)&&range(c.blue,0,1)&&range(c.alpha,0,1);
        };
        return range(value.center,0,360) && value.center<360 &&
            range(value.outer_start,-180,180) && range(value.inner_start,-180,180) &&
            range(value.inner_end,-180,180) && range(value.outer_end,-180,180) &&
            value.outer_start<=value.inner_start && value.inner_start<=value.inner_end &&
            value.inner_end<=value.outer_end && range(value.width,24,8192) && range(value.height,18,8192) &&
            range(value.inset,0,128) && 2*value.inset<value.width &&
            range(value.track_height,1,value.height) && range(value.marker_width,1,32) &&
            range(value.inner_height,value.track_height,value.height) && color(value.marker) &&
            color(value.focus) && color(value.track) && value.accessibility_name.size()<=65536 &&
            value.accessibility_name.find('\0')==std::string::npos && ii::core::valid_utf8(value.accessibility_name);
    }

    // A failed replacement leaves the previous value unchanged.
    bool set_configuration(ColorRangeConfiguration value) {
        if (!validate(value)) return false;configuration_=std::move(value);return true;
    }
    [[nodiscard]] const ColorRangeConfiguration& configuration() const noexcept {return configuration_;}

    // Center accepts any finite rotation and wraps; boundaries are clamped to
    // their immediate neighbors, retaining a single contiguous interval.
    bool set(ColorRangePart part,double value) noexcept {
        if (!std::isfinite(value)) return false;
        switch(part) {
        case ColorRangePart::center: configuration_.center=wrap(value);return true;
        case ColorRangePart::outer_start: configuration_.outer_start=std::clamp(value,-180.0,configuration_.inner_start);return true;
        case ColorRangePart::inner_start: configuration_.inner_start=std::clamp(value,configuration_.outer_start,configuration_.inner_end);return true;
        case ColorRangePart::inner_end: configuration_.inner_end=std::clamp(value,configuration_.inner_start,configuration_.outer_end);return true;
        case ColorRangePart::outer_end: configuration_.outer_end=std::clamp(value,configuration_.inner_end,180.0);return true;
        }
        return false;
    }

    [[nodiscard]] double value(ColorRangePart part) const noexcept {
        switch(part) {
        case ColorRangePart::center:return configuration_.center;
        case ColorRangePart::outer_start:return configuration_.outer_start;
        case ColorRangePart::inner_start:return configuration_.inner_start;
        case ColorRangePart::inner_end:return configuration_.inner_end;
        case ColorRangePart::outer_end:return configuration_.outer_end;
        }
        return 0;
    }

    // The positions are in local logical pixels and correspond to outer
    // start, inner start, inner end and outer end, respectively. A circular
    // boundary at 0° is represented at the start of the displayed spectrum.
    [[nodiscard]] std::optional<std::array<double,4>> positions(double width) const noexcept {
        if (!std::isfinite(width)||width<=2*configuration_.inset||width>8192) return std::nullopt;
        const std::array offsets{configuration_.outer_start,configuration_.inner_start,
                                 configuration_.inner_end,configuration_.outer_end};
        std::array<double,4> result{};
        for (std::size_t i=0;i<result.size();++i)
            result[i]=configuration_.inset+(width-2*configuration_.inset)*wrap(configuration_.center+offsets[i])/360;
        return result;
    }

    // Resolve nearby pointer input to a boundary; elsewhere the pointer
    // translates the complete interval. Ties favor the first visible marker.
    [[nodiscard]] ColorRangePart hit(double x,double width,double tolerance=8) const noexcept {
        const auto points=positions(width);
        if (!points || !std::isfinite(x) || !std::isfinite(tolerance) || tolerance<0) return ColorRangePart::center;
        double best=tolerance;std::size_t selected=points->size();
        for (std::size_t i=0;i<points->size();++i) {
            const auto distance=std::abs((*points)[i]-x);
            if (distance<best || (selected==points->size() && distance==best)) {best=distance;selected=i;}
        }
        return selected==points->size() ? ColorRangePart::center : static_cast<ColorRangePart>(selected+1);
    }

  private:
    [[nodiscard]] static double wrap(double value) noexcept {
        value=std::fmod(value,360.0);return value<0 ? value+360.0 : value;
    }
    ColorRangeConfiguration configuration_;
};
} // namespace ii::gui

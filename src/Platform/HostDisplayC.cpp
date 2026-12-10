#include "HostDisplayC.h"
#include "Host.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <string_view>

namespace {
// Diagnostics are copied into caller-owned storage and never outlive a call.
int failure(char *output,std::size_t capacity,std::string_view message) noexcept {
    if (output && capacity) {
        const auto count=std::min(capacity-1,message.size());
        std::memcpy(output,message.data(),count);output[count]='\0';
    }
    return 1;
}
}
extern "C" int iigui_host_display_physical(void *borrowed,int32_t *width,int32_t *height,
    double *width_mm,double *height_mm,char *error,std::size_t capacity) {
    if (error && capacity) error[0]='\0';
    if (!borrowed || !width || !height || !width_mm || !height_mm)
        return failure(error,capacity,"An existing host and every output are required");
    try {
        const auto& host=*static_cast<const ii::gui::Host*>(borrowed);
        const auto pixels=host.display_pixels();
        if (!pixels) return failure(error,capacity,pixels.error().message);
        const auto physical=host.display_physical_size();
        if (!physical) return failure(error,capacity,physical.error().message);
        *width=pixels->width;*height=pixels->height;
        *width_mm=physical->width_mm;*height_mm=physical->height_mm;
        return 0;
    } catch (const std::exception& exception) {return failure(error,capacity,exception.what());}
      catch (...) {return failure(error,capacity,"Cannot query display dimensions");}
}
extern "C" int iigui_host_display_color_profile(void *borrowed,std::size_t maximum,
    std::uint8_t *buffer,std::size_t buffer_capacity,std::size_t *size,int *srgb,char *error,std::size_t capacity) {
    if(error && capacity)error[0]='\0';
    if(!borrowed || !size || !srgb || (!buffer && buffer_capacity))
        return failure(error,capacity,"An existing host and valid output storage are required");
    try {
        const auto profile=static_cast<const ii::gui::Host*>(borrowed)->display_color_profile(maximum);
        if(!profile)return failure(error,capacity,profile.error().message);
        if(buffer && buffer_capacity<profile->bytes.size())return failure(error,capacity,"Display profile output storage is too small");
        if(buffer && !profile->bytes.empty())std::memcpy(buffer,profile->bytes.data(),profile->bytes.size());
        *size=profile->bytes.size();*srgb=profile->standard_srgb ? 1 : 0;
        return 0;
    } catch(const std::exception& exception){return failure(error,capacity,exception.what());}
      catch(...){return failure(error,capacity,"Cannot query the display ICC profile");}
}

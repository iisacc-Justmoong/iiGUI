#include "WaylandColorOutput.h"
#include "color-management-v1-client-protocol.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <stdexcept>
#include <unistd.h>

namespace ii::gui::detail {
struct WaylandColorOutput::Impl final {
    wp_color_management_output_v1* output=nullptr;
    wp_image_description_v1* description=nullptr;
    wp_image_description_info_v1* information=nullptr;
    std::size_t budget=0;
    std::function<void()> changed;
    DisplayColorProfile value;
    bool complete=false,too_large=false,invalid=false,srgb_primaries=false,srgb_transfer=false;

    Impl(wp_color_manager_v1* manager,wl_output* native,std::size_t maximum,std::function<void()> notify)
        :budget(maximum),changed(std::move(notify)) {
        if (!manager || !native || !budget) throw std::invalid_argument("A Wayland output and profile byte limit are required");
        output=wp_color_manager_v1_get_output(manager,native);
        if (!output) throw std::runtime_error("Cannot request the Wayland output color description");
        static const wp_color_management_output_v1_listener listener{.image_description_changed=+[](void* raw,wp_color_management_output_v1*) {
            static_cast<Impl*>(raw)->refresh();
        }};
        wp_color_management_output_v1_add_listener(output,&listener,this);
        refresh();
    }
    ~Impl() {clear();if(output)wp_color_management_output_v1_destroy(output);}
    void notify() noexcept {try {if(changed)changed();} catch (...) {}}
    void clear() noexcept {
        if(information){wp_image_description_info_v1_destroy(information);information=nullptr;}
        if(description){wp_image_description_v1_destroy(description);description=nullptr;}
    }
    void refresh() noexcept {
        clear();value={};complete=too_large=invalid=srgb_primaries=srgb_transfer=false;
        description=wp_color_management_output_v1_get_image_description(output);
        if (!description) {invalid=complete=true;notify();return;}
        static const wp_image_description_v1_listener listener{
            .failed=+[](void* raw,wp_image_description_v1*,std::uint32_t,const char*) {
                auto& self=*static_cast<Impl*>(raw);self.invalid=self.complete=true;self.notify();
            },
            .ready=+[](void* raw,wp_image_description_v1* description,std::uint32_t) {
                auto& self=*static_cast<Impl*>(raw);
                self.information=wp_image_description_v1_get_information(description);
                if (!self.information) {self.invalid=self.complete=true;self.notify();return;}
                wp_image_description_info_v1_add_listener(self.information,&information_listener,&self);
            },
            .ready2=+[](void*,wp_image_description_v1*,std::uint32_t,std::uint32_t) {} // Bound at protocol version 1.
        };
        wp_image_description_v1_add_listener(description,&listener,this);
        notify();
    }
    static const wp_image_description_info_v1_listener information_listener;
};

const wp_image_description_info_v1_listener WaylandColorOutput::Impl::information_listener{
    .done=+[](void* raw,wp_image_description_info_v1* info) {
        auto& self=*static_cast<Impl*>(raw);
        self.value.standard_srgb=self.value.bytes.empty() && !self.invalid && !self.too_large &&
            self.srgb_primaries && self.srgb_transfer;
        self.complete=true;wp_image_description_info_v1_destroy(info);self.information=nullptr;self.notify();
    },
    .icc_file=+[](void* raw,wp_image_description_info_v1*,std::int32_t fd,std::uint32_t size) {
        auto& self=*static_cast<Impl*>(raw);
        struct Close final {int fd;~Close(){if(fd>=0)::close(fd);}} close{fd};
        if(fd<0 || !size){self.invalid=true;return;}
        if(size>self.budget){self.too_large=true;return;}
        try {
            std::vector<std::uint8_t> data(size);std::size_t offset=0;
            while(offset<data.size()) {
                const auto n=::pread(fd,data.data()+offset,data.size()-offset,static_cast<off_t>(offset));
                if(n<0 && errno==EINTR)continue;
                if(n<=0){self.invalid=true;return;}
                offset+=static_cast<std::size_t>(n);
            }
            self.value.bytes=std::move(data);
        } catch (...) {self.invalid=true;}
    },
    .primaries=+[](void* raw,wp_image_description_info_v1*,std::int32_t rx,std::int32_t ry,std::int32_t gx,std::int32_t gy,
                   std::int32_t bx,std::int32_t by,std::int32_t wx,std::int32_t wy) {
        static_cast<Impl*>(raw)->srgb_primaries=std::array{rx,ry,gx,gy,bx,by,wx,wy}==
            std::array<std::int32_t,8>{640000,330000,300000,600000,150000,60000,312700,329000};
    },
    .primaries_named=+[](void* raw,wp_image_description_info_v1*,std::uint32_t name) {
        if(name==WP_COLOR_MANAGER_V1_PRIMARIES_SRGB)static_cast<Impl*>(raw)->srgb_primaries=true;
    },
    .tf_power=+[](void*,wp_image_description_info_v1*,std::uint32_t) {},
    .tf_named=+[](void* raw,wp_image_description_info_v1*,std::uint32_t name) {
        static_cast<Impl*>(raw)->srgb_transfer=name==WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_SRGB;
    },
    .luminances=+[](void*,wp_image_description_info_v1*,std::uint32_t,std::uint32_t,std::uint32_t) {},
    .target_primaries=+[](void*,wp_image_description_info_v1*,std::int32_t,std::int32_t,std::int32_t,std::int32_t,
                          std::int32_t,std::int32_t,std::int32_t,std::int32_t) {},
    .target_luminance=+[](void*,wp_image_description_info_v1*,std::uint32_t,std::uint32_t) {},
    .target_max_cll=+[](void*,wp_image_description_info_v1*,std::uint32_t) {},
    .target_max_fall=+[](void*,wp_image_description_info_v1*,std::uint32_t) {}
};

WaylandColorOutput::WaylandColorOutput(wp_color_manager_v1* manager,wl_output* output,std::size_t maximum,
                                       std::function<void()> changed)
    :impl_(std::make_unique<Impl>(manager,output,maximum,std::move(changed))) {}
WaylandColorOutput::~WaylandColorOutput()=default;
core::Result<DisplayColorProfile> WaylandColorOutput::profile(std::size_t maximum_bytes) const {
    if(!maximum_bytes)return core::fail(core::ErrorCode::invalid_argument,"A display profile byte limit is required");
    if(!impl_->complete)return core::fail(core::ErrorCode::busy,"The Wayland display color description is pending");
    if(impl_->too_large || impl_->value.bytes.size()>maximum_bytes)
        return core::fail(core::ErrorCode::out_of_range,"The display ICC profile exceeds its byte limit");
    if(impl_->invalid || (impl_->value.bytes.empty() && !impl_->value.standard_srgb))
        return core::fail(core::ErrorCode::unsupported,"The Wayland output has no supported ICC or sRGB description");
    try {return impl_->value;}
    catch (...) {return core::fail(core::ErrorCode::failed,"Cannot copy the display ICC profile",std::current_exception());}
}
} // namespace ii::gui::detail

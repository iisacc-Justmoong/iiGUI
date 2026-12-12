#ifdef _WIN32
#include <windows.h>
#endif
#include <iiGUI/Image.h>
#include <cstdint>
#include <vector>

int main() {
    const std::vector<std::uint8_t> pixels{1,2,3,4};
    const auto plain=ii::gui::rgba_image(1,1,pixels);
    const auto budgeted=ii::gui::rgba_image(1,1,pixels,ii::gui::ImageBudget{1});
    const auto device=ii::gui::device_rgba_image(1,1,pixels);
    if(!plain || !budgeted || !device) return 1;
    return (*plain)->width()==1 && (*budgeted)->height()==1 && (*device)->rgba()[3]==4 ? 0 : 1;
}

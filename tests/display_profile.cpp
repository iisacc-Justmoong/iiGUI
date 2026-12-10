#include <iiGUI/Host.h>
#include <iiGUI/HostDisplayC.h>
#include <array>
#include <stdexcept>
#include <thread>

using namespace ii::gui;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(){
    Host host;
    check(bool(host.set_display_profile_handler([]{})),"Cannot register the owner callback");
    check(!host.display_color_profile(4096),"An unopened host reported a display profile");
    bool rejected=false;
    std::thread other([&]{rejected=!host.set_display_profile_handler([]{});});other.join();
    check(rejected,"A non-owner thread changed the display callback");
    std::array<char,128> error{};std::size_t size=42;int srgb=7;
    check(iigui_host_display_color_profile(&host,4096,nullptr,0,&size,&srgb,error.data(),error.size())!=0 &&
          size==42 && srgb==7,"A failed C query modified its output values");
    check(iigui_host_display_color_profile(nullptr,4096,nullptr,0,&size,&srgb,error.data(),error.size())!=0,
          "A C query accepted a missing host");
}

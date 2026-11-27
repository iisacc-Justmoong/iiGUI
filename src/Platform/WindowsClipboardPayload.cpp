#include "WindowsClipboardPayload.h"
#include <algorithm>

namespace ii::gui::detail {
namespace { constexpr std::uint64_t maximum=64ull*1024*1024; }
core::Result<std::vector<std::uint8_t>> windows_clipboard_encode(std::span<const std::uint8_t> data){
    if(data.size()>maximum)return core::fail(core::ErrorCode::out_of_range,"Windows clipboard format exceeds its budget");
    std::vector<std::uint8_t> result(8+data.size());const auto size=std::uint64_t(data.size());
    for(unsigned i=0;i<8;++i)result[i]=std::uint8_t(size>>(i*8));
    std::copy(data.begin(),data.end(),result.begin()+8);return result;
}
core::Result<std::vector<std::uint8_t>> windows_clipboard_decode(std::span<const std::uint8_t> data){
    if(data.size()<8)return core::fail(core::ErrorCode::invalid_argument,"Windows clipboard format is truncated");
    std::uint64_t size=0;for(unsigned i=0;i<8;++i)size|=std::uint64_t(data[i])<<(i*8);
    if(size>maximum||size>data.size()-8)return core::fail(core::ErrorCode::out_of_range,"Invalid Windows clipboard format length");
    return std::vector<std::uint8_t>(data.begin()+8,data.begin()+8+std::size_t(size));
}
}

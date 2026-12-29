#pragma once
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace native_mods {
// Only a single sibling DLL can be designated as the entry module. Helper
// DLLs in the same archive are never selected by extension or load order.
inline std::filesystem::path declaredModule(const std::filesystem::path& directory) {
    auto manifest=directory/L"native.plugin";
    std::error_code ec;
    if(std::filesystem::file_size(manifest,ec)>70 || ec) return {};
    std::ifstream in(manifest,std::ios::binary);
    std::string name(std::istreambuf_iterator<char>{in},{});
    if(name.ends_with("\r\n")) name.resize(name.size()-2);
    else if(name.ends_with('\n')) name.pop_back();
    if(!name.ends_with(".dll") || name.size()<5 || name.size()>68) return {};
    auto stem=name.substr(0,name.size()-4);
    if(stem.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=stem.npos)
        return {};
    return directory/name;
}
}

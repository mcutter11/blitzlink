#pragma once
#include "runtime_files.hpp"
#include <commdlg.h>
#include <fstream>
#include <string_view>

namespace package {
inline bool gameFolder(const Path& p){
    std::error_code ec;
    return !p.empty() && p.is_absolute() &&
        std::filesystem::is_regular_file(p/L"hoi4.exe",ec) &&
        std::filesystem::is_regular_file(p/L"steam_api64.dll",ec);
}
inline Path registryPath(HKEY key,const wchar_t* location,const wchar_t* value,DWORD view=0){
    wchar_t path[32768]{};
    DWORD n=sizeof(path);
    if(RegGetValueW(key,location,value,RRF_RT_REG_SZ|view,nullptr,path,&n)!=ERROR_SUCCESS)
        return {};
    return path;
}
inline Path localGame(const Path& folder){
    if(gameFolder(folder)) return folder;
    auto child=folder/L"Hearts of Iron IV";
    return gameFolder(child)?child:Path{};
}
inline Path steamGame(const Path& steam){
    if(steam.empty() || !steam.is_absolute()) return {};
    auto common=Path(L"steamapps")/L"common"/L"Hearts of Iron IV";
    if(gameFolder(steam/common)) return steam/common;
    std::ifstream libraries(steam/L"steamapps"/L"libraryfolders.vdf");
    std::string line;
    while(std::getline(libraries,line)){
        auto k=line.find("\"path\"");
        if(k==line.npos) continue;
        auto a=line.find('"',k+6);
        if(a==line.npos) continue;
        auto b=line.find('"',a+1);
        if(b==line.npos) continue;
        auto path=line.substr(a+1,b-a-1);
        for(size_t i=0;(i=path.find("\\\\",i))!=path.npos;++i) path.erase(i,1);
        int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path.data(),int(path.size()),nullptr,0);
        if(n<=0) continue;
        std::wstring wide(n,0);
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path.data(),int(path.size()),wide.data(),n);
        if(wide.starts_with(L"\\\\") || wide.find(L'\0')!=wide.npos) continue;
        auto candidate=Path(wide)/common;
        if(gameFolder(candidate)) return candidate;
    }
    return {};
}
inline Path locateGame(const Path& folder){
    auto local=localGame(folder);
    if(!local.empty()) return local;
    auto installed=registryPath(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Steam App 394360",
        L"InstallLocation",RRF_SUBKEY_WOW6432KEY);
    if(gameFolder(installed)) return installed;
    auto steam=steamGame(registryPath(HKEY_CURRENT_USER,L"Software\\Valve\\Steam",L"SteamPath"));
    if(!steam.empty()) return steam;
    auto systemSteam=steamGame(registryPath(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Valve\\Steam",
                                           L"InstallPath",RRF_SUBKEY_WOW6432KEY));
    if(!systemSteam.empty()) return systemSteam;
    wchar_t file[32768]{};
    OPENFILENAMEW dlg{};dlg.lStructSize=sizeof(dlg);
    dlg.lpstrFilter=L"Hearts of Iron IV (hoi4.exe)\0hoi4.exe\0\0";
    dlg.lpstrFile=file;dlg.nMaxFile=DWORD(std::size(file));
    dlg.lpstrTitle=L"Blitzlink - Select the original hoi4.exe";
    dlg.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_DONTADDTORECENT;
    if(!GetOpenFileNameW(&dlg)) return {};
    return Path(file).parent_path();
}
}

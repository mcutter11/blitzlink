// Ship only our adapter. The original game and Steam SDK stay on the player's PC.
#include "game_path.hpp"
#include "mods.hpp"
#include "module_payload.hpp"
#include <string_view>

namespace {
using namespace package;
constexpr char original[]="d4584fdaf6593ca08696715c8fb773a87bde28727c92b6b7f796c9b01aab16fe";
constexpr char variant[]="b42373533ecd3715636c66a8bcfcc3ed4cf2c6f83fc5a6c9b65f6f6e700ab471";
constexpr DWORD sizeOfGame=56600184;
constexpr size_t gameSdkName=51412308;
constexpr char modName[]="HOI4-Direct.dll";
static_assert(sizeof(modName)==sizeof("steam_api64.dll"));

int error(int code,const wchar_t* message) {
    MessageBoxW(nullptr,message,L"Blitzlink",MB_OK|MB_ICONERROR);
    return code;
}
int play(const Path& root) {
    Handle guard(CreateMutexW(nullptr,FALSE,L"Local\\HOI4.DirectIP.1.20.2.1"));
    if(!guard || GetLastError()==ERROR_ALREADY_EXISTS)
        return error(2,L"Close the other Blitzlink session before starting another.");
    auto source=root/L"hoi4.exe";
    if(!std::filesystem::is_regular_file(source) || !std::filesystem::is_regular_file(root/L"steam_api64.dll"))
        return error(3,L"Select the original hoi4.exe in a complete Steam game installation.");
    if(!matches(moduleBytes,moduleDigest)) return error(4,L"Damaged Blitzlink package.");
    auto executable=root/L"hoi4-direct-game.exe";
    RuntimeFile module(root/L"HOI4-Direct.dll"),copy(executable);
    {
        auto game=loadGame(source,sizeOfGame);
        if(game.size()!=sizeOfGame || !matches(game,original) ||
           std::memcmp(game.data()+gameSdkName,"steam_api64.dll",sizeof(modName)))
            return error(5,L"This mod requires the original Windows HOI4 1.20.2.1 (cd8b) build.");
        // Change only the named dependency on a separate, version-locked copy.
        std::memcpy(game.data()+gameSdkName,modName,sizeof(modName));
        if(!matches(game,variant)) return error(6,L"Unexpected game build.");
        if(!module.stage(moduleBytes) || !copy.stage(game))
            return error(7,L"Cannot prepare HOI4-Direct.dll and hoi4-direct-game.exe. Check for older files, write access and 60 MB of free space.");
    }
    std::wstring command=L"\""+executable.wstring()+L"\"";
    mods::Session session;
    try {
        auto docs=mods::knownFolder(FOLDERID_Documents)/L"Paradox Interactive"/L"Hearts of Iron IV";
        session.prepare(mods::knownFolder(FOLDERID_LocalAppData)/L"BlitzLink",docs/L"mod");
        session.mountData(docs);
    } catch(const mods::Error& e) {
        return error(13,e.message.c_str());
    } catch(const std::exception&) {
        return error(13,L"Cannot prepare mods. Check the BlitzLink folder in Local AppData and your Documents folder.");
    }
    try {
        session.stageUI(root);
    } catch(const mods::Error& e) {
        return error(15,e.message.c_str());
    } catch(const std::exception&) {
        return error(15,L"Cannot stage BlitzLink UI files. Check permissions and available space.");
    }
    // Replace any inherited list, including on launches with no native packages.
    if(!SetEnvironmentVariableA("BLITZLINK_MODSET_V1",session.fingerprint.c_str()) ||
       !SetEnvironmentVariableW(L"BLITZLINK_NATIVE_V1",session.nativePaths.c_str()))
        return error(14,L"Cannot prepare the native plugin list.");
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,root.c_str(),&si,&pi))
        return error(8,L"Cannot start Blitzlink. Check your game installation and Steam sign-in.");
    Handle child(pi.hProcess);
    CloseHandle(pi.hThread);
    if(WaitForSingleObject(child.value,INFINITE)!=WAIT_OBJECT_0) return 9;
    DWORD result{};
    return GetExitCodeProcess(child.value,&result) ? int(result) : 10;
}
}

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR args,int) {
    if(std::wstring_view(args).find_first_not_of(L" \t\r\n")!=std::wstring_view::npos) return 11;
    try {
        std::wstring path(32768,0);
        auto count=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
        if(!count || count>=path.size()) return 1;
        path.resize(count);
        auto root=package::locateGame(std::filesystem::path(path).parent_path());
        return root.empty()?0:play(root);
    } catch (...) { return error(12,L"Check the game folder and available space."); }
}

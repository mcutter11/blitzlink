#pragma once
#include "runtime_files.hpp"
#include "plugin_manifest.hpp"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../vendor/miniz/miniz.h"
#include <shlobj.h>
#include <fstream>
#include <memory>
#include <string_view>

namespace package::mods {
namespace fs=std::filesystem;
struct Error { std::wstring message; };

inline Path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR value=nullptr;
    if(FAILED(SHGetKnownFolderPath(id,0,nullptr,&value)))
        throw Error{L"Cannot locate the Windows user folder."};
    Path result(value);
    CoTaskMemFree(value);
    return result;
}

inline bool equal(const Path& a,const wchar_t* b) {
    return CompareStringOrdinal(a.c_str(),-1,b,-1,TRUE)==CSTR_EQUAL;
}

inline Path safePath(std::string name) {
    std::replace(name.begin(),name.end(),'\\','/');
    if(name.ends_with('/')) name.pop_back();
    if(name.empty() || name.starts_with('/') || name.find("//")!=name.npos ||
       name.find_first_of(":*?\"<>|")!=name.npos ||
       std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32;}))
        throw Error{L"Unsafe ZIP path."};
    Path path(std::u8string(name.begin(),name.end()));
    for(const auto& part:path) {
        auto s=part.wstring();
        if(s.empty() || s.back()==L'.' || s.back()==L' ')
            throw Error{L"Unsafe ZIP path."};
        s=s.substr(0,s.find_first_of(L". "));
        if(equal(s,L"CON") || equal(s,L"PRN") || equal(s,L"AUX") || equal(s,L"NUL") ||
           equal(s,L"CONIN$") || equal(s,L"CONOUT$") ||
           (s.size()==4 && std::wstring_view(L"0123456789\u00B9\u00B2\u00B3").find(s[3])!=s.npos &&
            (equal(s.substr(0,3),L"COM") || equal(s.substr(0,3),L"LPT"))))
            throw Error{L"Reserved Windows filename."};
    }
    return path;
}

struct Reader {
    mz_zip_archive zip{};
    ~Reader(){ if(zip.m_pState) mz_zip_reader_end(&zip); }
};
using File=std::unique_ptr<FILE,decltype(&fclose)>;
struct Budget {
    uint64_t bytes=4ull<<30;
    unsigned files=100000;
};

// Hash length-prefixed archives in load order using the same handles as extraction.
class ModSet {
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_HASH_HANDLE hash{};
    void append(void* bytes,ULONG n) {
        if(BCryptHashData(hash,static_cast<PUCHAR>(bytes),n,0)<0)
            throw Error{L"Cannot hash mod archive."};
    }
public:
    ModSet()=default;
    ModSet(const ModSet&)=delete;
    ~ModSet(){if(hash) BCryptDestroyHash(hash);if(alg) BCryptCloseAlgorithmProvider(alg,0);}
    void add(FILE* input,uint64_t size) {
        if(!hash && (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0 ||
                     BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)<0))
            throw Error{L"Cannot start mod compatibility check."};
        append(&size,sizeof(size));
        unsigned char buf[65536];
        while(size) {
            auto n=ULONG(std::min<uint64_t>(sizeof(buf),size));
            if(fread(buf,1,n,input)!=n) throw Error{L"Cannot read mod archive."};
            append(buf,n);
            size-=n;
        }
        rewind(input);
    }
    std::string finish(){
        unsigned char sum[32];
        if(BCryptFinishHash(hash,sum,sizeof(sum),0)<0) throw Error{L"Cannot checksum mods."};
        std::string result;
        for(auto b:sum) {
            result+="0123456789abcdef"[b>>4];
            result+="0123456789abcdef"[b&15];
        }
        return result;
    }
};

inline Path unpack(const Path& archive,const Path& dest,Budget& budget,ModSet* set=nullptr) {
    File input(_wfopen(archive.c_str(),L"rb"),fclose);
    Reader reader;
    auto z=&reader.zip;
    auto size=fs::file_size(archive);
    if(!input || size>(2ull<<30)) throw Error{L"Cannot read ZIP (maximum 2 GiB)."};
    if(set) set->add(input.get(),size);
    if(!mz_zip_reader_init_cfile(z,input.get(),0,0))
        throw Error{L"Cannot read ZIP (maximum 2 GiB)."};
    Path descriptor,native,manifest;
    for(unsigned i=0;i<mz_zip_reader_get_num_files(z);++i) {
        mz_zip_archive_file_stat info{};
        if(!mz_zip_reader_file_stat(z,i,&info) ||
           mz_zip_reader_get_filename(z,i,nullptr,0)!=strlen(info.m_filename)+1 ||
           ((info.m_external_attr>>16)&0170000)==0120000)
            throw Error{L"Invalid ZIP entry or symbolic link."};
        if(!budget.files || info.m_uncomp_size>budget.bytes)
            throw Error{L"Mods exceed 100,000 entries or 4 GiB unpacked."};
        --budget.files;
        budget.bytes-=info.m_uncomp_size;
        auto relative=safePath(info.m_filename);
        if(info.m_is_directory) continue;
        if(!info.m_is_supported) throw Error{L"Encrypted or unsupported compression."};
        auto out=dest/relative;
        fs::create_directories(out.parent_path());
        Handle file(CreateFileW(out.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        auto write=[](void* h,mz_uint64,const void* data,size_t n)->size_t {
            DWORD written{};
            return n<=MAXDWORD && WriteFile(h,data,DWORD(n),&written,nullptr) ? written : 0;
        };
        if(!file || !mz_zip_reader_extract_to_callback(z,i,write,file.value,0))
            throw Error{L"Duplicate, corrupt or unwritable file: "+relative.wstring()};
        if(equal(relative.filename(),L"blitzlink.dll")) {
            if(!native.empty()) throw Error{L"Only one blitzlink.dll per ZIP is supported."};
            native=out.parent_path()/L"blitzlink.dll";
        }
        if(equal(relative.filename(),L"native.plugin")) {
            if(!manifest.empty()) throw Error{L"Only one native.plugin per ZIP is supported."};
            manifest=out;
        }
        if(equal(relative.filename(),L"descriptor.mod")) {
            if(!descriptor.empty()) throw Error{L"Package only one mod per ZIP."};
            descriptor=out;
        }
    }
    if(!manifest.empty()) {
        if(!native.empty()) throw Error{L"Choose native.plugin or the legacy blitzlink.dll layout, not both."};
        native=native_mods::declaredModule(manifest.parent_path());
        if(native.empty() || !fs::is_regular_file(native))
            throw Error{L"native.plugin must name one existing DLL in its own folder."};
    }
    if(!native.empty()) return native;
    if(descriptor.empty()) {
        for(auto dir:{L"common",L"events",L"interface",L"gfx",L"localisation",L"history",L"map",L"sound"})
            if(fs::is_directory(dest/dir)) return dest;
        throw Error{L"Include native.plugin and its DLL for a native plugin or descriptor.mod for a data mod."};
    }
    return descriptor.parent_path();
}
inline std::string utf8(const Path& path) {
    auto s=path.generic_u8string();
    return {s.begin(),s.end()};
}

// Generate the mount location ourselves. Never inherit an archive's path or archive field.
inline std::string descriptor(const Path& root,const Path& archive) {
    std::string name=utf8(archive.stem()),version="1.20.*",replacements;
    auto source=root/L"descriptor.mod";
    if(fs::exists(source)) {
        if(fs::file_size(source)>1024*1024) throw Error{L"descriptor.mod exceeds 1 MiB."};
        std::ifstream in(source);
        if(!in) throw Error{L"Cannot read descriptor.mod."};
        std::string line;
        while(std::getline(in,line)) {
            if(line.starts_with("\xef\xbb\xbf")) line.erase(0,3);
            auto start=line.find_first_not_of(" \t");
            if(start==line.npos) continue;
            auto end=line.find_first_of(" \t=",start);
            auto key=line.substr(start,end-start);
            if(key!="name" && key!="replace_path" && key!="supported_version") continue;
            auto eq=line.find_first_not_of(" \t",end);
            if(eq==line.npos || line[eq]!='=') continue;
            auto first=line.find_first_not_of(" \t",eq+1);
            if(first==line.npos || line[first]!='"') continue;
            auto last=line.find('"',first+1);
            if(last==line.npos || last==first+1) continue;
            auto value=line.substr(first+1,last-first-1);
            if(key=="name") name=value;
            else if(key=="supported_version") version=value;
            else replacements+="replace_path=\""+utf8(safePath(value))+"\"\n";
        }
    }
    return "name=\""+name+"\"\nsupported_version=\""+version+"\"\n"+
        replacements+"path=\""+utf8(root)+"\"\n";
}

// Some HOI4 playsets ignore -mod. Add generated descriptors after the
// user's entries for this process lifetime, preserving all other settings.
class Playset {
    Path original,backup;
    std::unique_ptr<RuntimeFile> temporary;
    bool moved{};
public:
    ~Playset(){
        temporary.reset();
        // Never replace a file created by another program.
        if(moved && !MoveFileW(backup.c_str(),original.c_str()))
            MessageBoxW(nullptr,backup.c_str(),L"BlitzLink could not restore dlc_load.json. Original saved at",MB_ICONERROR);
    }
    void mount(const Path& path,const std::string& names){
        if(names.empty()) return;
        original=path;
        backup=path;
        backup+=L".blitzlink-backup";
        if(fs::exists(backup))
            throw Error{L"Previous playset backup found. Check and restore it before loading data mods:\n"+backup.wstring()};
        bool existing=fs::exists(path);
        std::string json=R"({"disabled_dlcs":[],"enabled_mods":[]})";
        if(existing){
            auto size=fs::file_size(path);
            if(size>4*1024*1024) throw Error{L"Playset exceeds 4 MiB."};
            auto bytes=loadGame(path,DWORD(size));
            if(bytes.empty()) throw Error{L"Cannot read dlc_load.json."};
            json.assign(bytes.begin(),bytes.end());
        }
        auto key=json.find("\"enabled_mods\"");
        auto skip=[&](size_t pos){return json.find_first_not_of(" \t\r\n",pos);};
        auto invalid=[](){throw Error{L"Expected an enabled_mods list in dlc_load.json."};};
        if(key==json.npos || json.find("\"enabled_mods\"",key+14)!=json.npos) invalid();
        auto i=skip(key+14);
        if(i==json.npos || json[i]!=':') invalid();
        i=skip(i+1);
        if(i==json.npos || json[i]!='[') invalid();
        i=skip(i+1);
        bool populated=false;
        while(i<json.size() && json[i]!=']'){
            if(populated){
                if(json[i]!=',') invalid();
                i=skip(i+1);
            }
            if(i>=json.size() || json[i]!='"') invalid();
            ++i;
            while(i<json.size() && json[i]!='"') i+=json[i]=='\\'?2:1;
            if(i>=json.size()) invalid();
            i=skip(i+1);
            populated=true;
        }
        if(i>=json.size()) invalid();
        json.insert(i,(populated?",":"")+names);
        temporary=std::make_unique<RuntimeFile>(path);
        if(existing){
            if(!MoveFileW(path.c_str(),backup.c_str())) throw Error{L"Cannot back up dlc_load.json."};
            moved=true;
        }
        if(!temporary->stage(Bytes(reinterpret_cast<const unsigned char*>(json.data()),json.size()),false))
            throw Error{L"Cannot stage temporary dlc_load.json."};
    }
};

class Session {
    Playset playset;
    std::string descriptors;
    Path folder;
    std::vector<std::pair<Path,std::wstring>> overlays;
    std::vector<std::unique_ptr<RuntimeFile>> mounts;
public:
    std::wstring nativePaths;
    std::string fingerprint;
    Session()=default;
    Session(const Session&)=delete;
    Session& operator=(const Session&)=delete;
    ~Session() {
        mounts.clear();
        std::error_code ec;
        if(!folder.empty()) fs::remove_all(folder,ec);
    }
    // Some playsets ignore -mod. Opt-in native UI companions use unique,
    // temporary files in existing game data folders, never replacing game files.
    void stageUI(const Path& game) {
        for(const auto& [dir,prefix]:overlays) {
            size_t count=0;
            for(const auto& entry:fs::recursive_directory_iterator(dir)) {
                if(entry.is_directory()) continue;
                auto rel=entry.path().lexically_relative(dir);
                auto parent=rel.parent_path().generic_wstring();
                auto ext=rel.extension().wstring();
                bool valid=(parent==L"interface" && ext==L".gui") ||
                    (parent==L"localisation/english" && ext==L".yml") ||
                    (ext==L".txt" && (parent==L"common/scripted_guis" || parent==L"common/ideas" ||
                     parent==L"common/scripted_effects" || parent==L"common/on_actions" ||
                     parent==L"common/dynamic_modifiers" || parent==L"common/modifier_definitions"));
                auto size=entry.file_size();
                if(!valid || !rel.filename().wstring().starts_with(prefix) ||
                   size==0 || size>4*1024*1024 || ++count>64)
                    throw Error{L"Invalid BlitzLink UI file: "+rel.wstring()};
                auto dest=game/rel;
                auto current=game;
                for(const auto& part:rel.parent_path()) {
                    current/=part;
                    auto attr=GetFileAttributesW(current.c_str());
                    if(attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_REPARSE_POINT) ||
                       !(attr&FILE_ATTRIBUTE_DIRECTORY))
                        throw Error{L"Missing or redirected UI directory: "+current.wstring()};
                }
                auto file=std::make_unique<RuntimeFile>(dest);
                auto bytes=loadGame(entry.path(),DWORD(size));
                if(bytes.empty() || !file->stage(bytes,false))
                    throw Error{L"Cannot add temporary UI file. Check write access or an existing file:\n"+dest.wstring()};
                mounts.push_back(std::move(file));
            }
            if(!count) throw Error{L"Empty BlitzLink UI package."};
        }
    }
    void mountData(const Path& docs){playset.mount(docs/L"dlc_load.json",descriptors);}
    std::wstring prepare(const Path& base,const Path& modDir) {
        auto inbox=base/L"mods";
        fs::create_directories(inbox);
        std::vector<Path> archives;
        for(auto& entry:fs::directory_iterator(inbox))
            if(equal(entry.path().extension(),L".zip") && entry.is_regular_file())
                archives.push_back(entry.path());
        if(archives.empty()) return {};
        std::sort(archives.begin(),archives.end(),[](const Path& a,const Path& b){
            return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
        });
        auto id=L"blitzlink_"+std::to_wstring(GetCurrentProcessId())+L"_"+std::to_wstring(GetTickCount64());
        auto temp=base/id;
        if(!fs::create_directory(temp)) throw Error{L"Cannot create the temporary mod folder."};
        folder=temp;
        size_t index=0;
        Budget budget;
        ModSet set;
        std::wstring args;
        for(auto& archive:archives) {
            try {
                auto number=std::to_wstring(index++);
                auto root=unpack(archive,folder/number,budget,&set);
                if(fs::is_regular_file(root)) {
                    if(!nativePaths.empty()) nativePaths+=L'|';
                    nativePaths+=root.wstring();
                    if(nativePaths.size()>30000) throw Error{L"Native plugin list too long."};
                    bool legacy=equal(root.filename(),L"blitzlink.dll");
                    auto overlay=root.parent_path()/(legacy?L"blitzlink-ui":L"ui");
                    if(fs::is_directory(overlay)) overlays.emplace_back(overlay,root.stem().wstring()+L"_");
                    auto companion=root.parent_path()/L"data";
                    if(!fs::is_regular_file(companion/L"descriptor.mod")) continue;
                    root=companion;
                }
                fs::create_directories(modDir);
                auto content=descriptor(root,archive);
                auto name=L"blitzlink_session_"+number+L".mod";
                auto mount=std::make_unique<RuntimeFile>(modDir/name);
                if(!mount->stage(Bytes(reinterpret_cast<const unsigned char*>(content.data()),content.size()),false))
                    throw Error{L"Cannot write temporary HOI4 descriptor."};
                mounts.push_back(std::move(mount));
                if(!descriptors.empty()) descriptors+=',';
                descriptors+="\"mod/"+utf8(name)+"\"";
                args+=L" -mod=mod/"+name;
                if(args.size()>30000) throw Error{L"Too many ZIPs for the Windows command line."};
            } catch(const Error& e) {
                throw Error{archive.filename().wstring()+L"\n"+e.message};
            } catch(const fs::filesystem_error&) {
                throw Error{archive.filename().wstring()+L"\nCheck filenames, permissions and disk space."};
            }
        }
        fingerprint=set.finish();
        return args;
    }
};
}


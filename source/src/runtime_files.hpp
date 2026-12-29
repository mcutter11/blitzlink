#pragma once
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <span>
#include <utility>
#include <vector>

namespace package {
using Bytes=std::span<const unsigned char>;
using Path=std::filesystem::path;

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h=INVALID_HANDLE_VALUE):value(h){}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    explicit operator bool() const { return value && value!=INVALID_HANDLE_VALUE; }
    void reset(HANDLE next=INVALID_HANDLE_VALUE) {
        if (*this) CloseHandle(value);
        value=next;
    }
    ~Handle(){reset();}
};

inline bool matches(Bytes data,const char* digest) {
    if (data.empty() || data.size()>MAXDWORD || std::strlen(digest)!=64) return false;
    BCRYPT_ALG_HANDLE provider{};
    if (BCryptOpenAlgorithmProvider(&provider,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return false;
    unsigned char sum[32]{};
    auto status=BCryptHash(provider,nullptr,0,const_cast<PUCHAR>(data.data()),DWORD(data.size()),sum,sizeof(sum));
    BCryptCloseAlgorithmProvider(provider,0);
    if (status<0) return false;
    constexpr char digits[]="0123456789abcdef";
    for(size_t i=0;i<sizeof(sum);++i)
        if(digest[2*i]!=digits[sum[i]>>4] || digest[2*i+1]!=digits[sum[i]&15]) return false;
    return true;
}
inline bool regular(HANDLE h,size_t n,BY_HANDLE_FILE_INFORMATION& info) {
    return GetFileInformationByHandle(h,&info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) &&
        !info.nFileSizeHigh && info.nFileSizeLow==n;
}
inline std::vector<unsigned char> loadGame(const Path& path,DWORD size) {
    Handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if(!file || !regular(file.value,size,info)) return {};
    std::vector<unsigned char> data(size);
    DWORD n{};
    if (!ReadFile(file.value,data.data(),size,&n,nullptr) || n!=size) return {};
    return data;
}

// Accept stale files only if identical. Hold a read handle while playing,
// then check file identity before removing either runtime file.
class RuntimeFile {
    Path path;
    Handle held;
    BY_HANDLE_FILE_INFORMATION id{};
    static void discard(HANDLE h) {
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(h,FileDispositionInfo,&disposition,sizeof(disposition));
    }
    static bool sameBytes(HANDLE h,Bytes expected) {
        unsigned char buffer[32768];
        while(!expected.empty()) {
            DWORD n=DWORD(std::min(expected.size(),sizeof(buffer))), read{};
            if (!ReadFile(h,buffer,n,&read,nullptr) || read!=n ||
                std::memcmp(buffer,expected.data(),n)) return false;
            expected=expected.subspan(n);
        }
        return true;
    }
public:
    explicit RuntimeFile(Path name):path(std::move(name)){}
    bool stage(Bytes data,bool reuseIdentical=true) {
        if (held || data.empty() || data.size()>MAXDWORD) return false;
        Handle fresh(CreateFileW(path.c_str(),GENERIC_WRITE|DELETE,0,nullptr,CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL,nullptr));
        if(fresh) {
            DWORD n{};
            if (!WriteFile(fresh.value,data.data(),DWORD(data.size()),&n,nullptr) || n!=data.size()) {
                discard(fresh.value);
                return false;
            }
            fresh.reset();
        } else if(!reuseIdentical || GetLastError()!=ERROR_FILE_EXISTS) return false;
        Handle reader(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (!reader || !regular(reader.value,data.size(),id) || id.nNumberOfLinks!=1 ||
            !sameBytes(reader.value,data)) return false;
        held.reset(reader.value);
        reader.value=INVALID_HANDLE_VALUE;
        return true;
    }
    ~RuntimeFile() {
        if (!held) return;
        held.reset();
        for(int i=0;i<12;++i) {
            Handle file(CreateFileW(path.c_str(),GENERIC_READ|DELETE,FILE_SHARE_READ,nullptr,
                                    OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(file) {
                BY_HANDLE_FILE_INFORMATION now{};
                if(regular(file.value,id.nFileSizeLow,now) && now.nNumberOfLinks==1 &&
                   now.dwVolumeSerialNumber==id.dwVolumeSerialNumber &&
                   now.nFileIndexHigh==id.nFileIndexHigh && now.nFileIndexLow==id.nFileIndexLow &&
                   CompareFileTime(&now.ftLastWriteTime,&id.ftLastWriteTime)==0) discard(file.value);
                return;
            }
            if(GetLastError()!=ERROR_SHARING_VIOLATION && GetLastError()!=ERROR_ACCESS_DENIED) return;
            Sleep(40);
        }
    }
};
}

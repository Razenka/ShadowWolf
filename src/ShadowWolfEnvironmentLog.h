// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Windows.h>
#include <TlHelp32.h>
#include <winver.h>
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
#include "ShadowWolfFlightDiagnostics.h"
#ifdef _MSC_VER
#pragma comment(lib, "Version.lib")
#endif
namespace ShadowWolf::EnvironmentLog {
    // Only on startup or the explicit extended-log snapshot. No retained paths,
    // module lists, version buffers, polling, or engine state changes.
    inline constexpr wchar_t Fold(wchar_t c) noexcept {
        return c>=L'A'&&c<=L'Z'?c+(L'a'-L'A'):c==L'\\'?L'/':c;
    }
    inline bool Matches(std::wstring_view text,std::wstring_view part) noexcept {
        if(text.size()!=part.size())return false;
        for(std::size_t i=0;i<text.size();++i)if(Fold(text[i])!=Fold(part[i]))return false;
        return true;
    }
    inline bool PluginPath(std::wstring_view path) noexcept {
        constexpr std::wstring_view marker=L"/skse/plugins/";
        if(path.size()<marker.size()+4||!Matches(path.substr(path.size()-4),L".dll"))return false;
        for(std::size_t i=0;i+marker.size()<path.size();++i)
            if(Matches(path.substr(i,marker.size()),marker))return true;
        return false;
    }
    inline std::string Utf8(std::wstring_view name){
        if(name.empty()||name.size()>1024)return "unknown";
        std::array<char,4096> buffer{};
        const auto n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,name.data(),static_cast<int>(name.size()),buffer.data(),static_cast<int>(buffer.size()),nullptr,nullptr);
        return n>0?std::string(buffer.data(),static_cast<std::size_t>(n)):"unknown";
    }
    inline std::string FileVersion(const wchar_t* path){
        DWORD ignored=0;
        const auto bytes=GetFileVersionInfoSizeW(path,&ignored);
        // Bound temporary memory even for unusual or malformed version resources.
        if(!bytes||bytes>256u*1024u)return "unknown";
        std::vector<std::byte> data(bytes);
        if(!GetFileVersionInfoW(path,0,bytes,data.data()))return "unknown";
        void* value=nullptr;UINT length=0;
        if(!VerQueryValueW(data.data(),L"\\",&value,&length)||!value||length<sizeof(VS_FIXEDFILEINFO))return "unknown";
        const auto* fixed=static_cast<const VS_FIXEDFILEINFO*>(value);
        if(fixed->dwSignature!=0xFEEF04BDu)return "unknown";
        const auto ms=fixed->dwFileVersionMS,ls=fixed->dwFileVersionLS;
        return std::to_string(ms>>16)+"."+std::to_string(ms&0xffffu)+"."+std::to_string(ls>>16)+"."+std::to_string(ls&0xffffu);
    }
    inline void Dependency(std::string_view label,const wchar_t* name,HMODULE module){
        if(!module){SKSE::log::info("Dependency {}: loaded=false version=unknown",label);return;}
        wchar_t path[1024]{};
        const auto n=GetModuleFileNameW(module,path,static_cast<DWORD>(std::size(path)));
        const auto version=n&&n<std::size(path)?FileVersion(path):std::string("unknown");
        SKSE::log::info("Dependency {}: loaded=true module={} file_version={} (disk resource, not negotiated API version)",label,Utf8(name),version);
    }
    inline void Startup(RE::TESDataHandler* data,const REL::Version& runtime) noexcept {
        try{
            const bool sky=data&&(data->LookupLoadedModByName("SkyUI_SE.esp")||data->LookupLoadedLightModByName("SkyUI_SE.esp"));
            SKSE::log::info("Dependency SkyUI: plugin_loaded={} version=unknown (plugin presence only)",sky);
            auto* po3=GetModuleHandleW(L"po3_PapyrusExtender.dll");
            if(po3)Dependency("Papyrus Extender",L"po3_PapyrusExtender.dll",po3);
            else Dependency("Papyrus Extender",L"po3_papyrusextender64.dll",GetModuleHandleW(L"po3_papyrusextender64.dll"));
            // File presence only; never initialize REL database merely for logging.
            wchar_t executable[1024]{};
            const auto n=GetModuleFileNameW(nullptr,executable,static_cast<DWORD>(std::size(executable)));
            if(n&&n<std::size(executable)){
                const auto suffix=runtime.wstring()+L".bin";
                const auto folder=std::filesystem::path(executable).parent_path()/L"Data"/L"SKSE"/L"Plugins";
                std::error_code seError,aeError;
                const bool se=std::filesystem::is_regular_file(folder/(L"version-"+suffix),seError);
                const bool ae=std::filesystem::is_regular_file(folder/(L"versionlib-"+suffix),aeError);
                SKSE::log::info("Dependency Address Library: runtime_file={} se_present={} ae_present={} se_query_error={} ae_query_error={} package_version=unknown (presence only; no content verification)",Utf8(suffix),se,ae,seError.value(),aeError.value());
            }else SKSE::log::info("Dependency Address Library: file presence unknown; package_version=unknown");
        }catch(...){SKSE::log::warn("Dependency diagnostic incomplete (read failed)");}
    }
    inline void LoadedModules() noexcept {
        if(!FlightDiagnostics::Details())return;
        try{
            const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,GetCurrentProcessId());
            if(snapshot==INVALID_HANDLE_VALUE){SKSE::log::info("COMPAT loaded DLL snapshot unavailable win_error={}",GetLastError());return;}
            struct CloseSnapshot{HANDLE value;~CloseSnapshot(){CloseHandle(value);}} close{snapshot};
            MODULEENTRY32W module{};module.dwSize=sizeof(module);
            unsigned matched=0,visited=0;
            SKSE::log::info("COMPAT loaded DLLs (SKSE/Plugins path; not proof of registered SKSE API or MO2 priority; file versions may be unknown)");
            if(!Module32FirstW(snapshot,&module)){SKSE::log::info("COMPAT loaded DLL enumeration unavailable win_error={}",GetLastError());return;}
            do{
                if(!FlightDiagnostics::Details())return;
                ++visited;
                if(PluginPath(module.szExePath)){
                    ++matched;
                    SKSE::log::info("COMPAT DLL name={} file_version={} image_size={}",Utf8(module.szModule),FileVersion(module.szExePath),module.modBaseSize);
                }
            }while(Module32NextW(snapshot,&module));
            const auto error=GetLastError();
            SKSE::log::info("COMPAT loaded DLLs complete={} matched={} visited={} win_error={}",error==ERROR_NO_MORE_FILES,matched,visited,error);
        }catch(...){SKSE::log::warn("COMPAT loaded DLL diagnostic incomplete (read failed)");}
    }
}

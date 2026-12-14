// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
namespace ShadowWolf::Logging {
    // Serialized by the existing spdlog sink mutex. One append-only session file.
    class BoundedFile {
    public:
        static constexpr std::uint64_t maximumSize=25'000'000;
        explicit BoundedFile(const std::filesystem::path& path, std::uint64_t limit=maximumSize)
            :limit_(limit) {
            if(limit_==0)throw std::invalid_argument("log limit");
            file_.exceptions(std::ios::badbit|std::ios::failbit);
            file_.open(path,std::ios::binary|std::ios::out|std::ios::trunc);
        }
        void Append(std::string_view line) {
            if(stopped_)return;
            // Never split a record; the first non-fitting record ends this session's log.
            if(line.size()>limit_-size_){stopped_=true;return;}
            if(line.empty())return;
            file_.write(line.data(),static_cast<std::streamsize>(line.size()));
            file_.flush();size_+=line.size();
            if(size_==limit_)stopped_=true;
        }
        void Flush(){if(!stopped_)file_.flush();}
        std::uint64_t Size()const noexcept{return size_;}
        bool Stopped()const noexcept{return stopped_;}
    private:
        std::ofstream file_;
        const std::uint64_t limit_;
        std::uint64_t size_=0;
        bool stopped_=false;
    };
}

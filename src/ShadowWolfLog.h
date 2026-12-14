// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SKSE/SKSE.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/base_sink.h>
#include <mutex>
#include <memory>
#include "ShadowWolfBoundedLog.h"
#include "ShadowWolfFlightDiagnostics.h"
namespace ShadowWolf::Logging {
    class Sink final : public spdlog::sinks::base_sink<std::mutex> {
    public:
        explicit Sink(const std::filesystem::path& path):file_(path){}
        void Mode(bool enabled){
            std::lock_guard lock(mutex_);
            if(failed_)throw std::runtime_error("log file unavailable");
            FlightDiagnostics::SetVerbose(enabled);
        }
    protected:
        void sink_it_(const spdlog::details::log_msg& message) override {
            if(failed_||file_.Stopped())return;
            try{spdlog::memory_buf_t formatted;formatter_->format(message,formatted);
                file_.Append({formatted.data(),formatted.size()});
                if(file_.Stopped())FlightDiagnostics::SetWritable(false);}
            catch(...){failed_=true;FlightDiagnostics::SetWritable(false);throw;}
        }
        void flush_() override {if(!failed_)try{file_.Flush();}catch(...){failed_=true;FlightDiagnostics::SetWritable(false);throw;}}
    private:BoundedFile file_;bool failed_=false;
    };
    inline std::shared_ptr<Sink> sink;
    inline bool Init(){
        FlightDiagnostics::SetWritable(false);
        try{auto path=SKSE::log::log_directory();if(!path)return false;*path/="ShadowWolf.log";
            auto next=std::make_shared<Sink>(*path);auto logger=std::make_shared<spdlog::logger>("ShadowWolf",next);
            logger->set_pattern("[%T.%e] [%=5t] [%L] %v");logger->set_level(spdlog::level::info);
            spdlog::set_default_logger(std::move(logger));sink=std::move(next);FlightDiagnostics::SetWritable(true);return true;
        }catch(...){return false;}
    }
    inline bool SetExtended(bool enabled){
        try{if(!sink)return false;sink->Mode(enabled);return true;}
        catch(...){SKSE::log::error("Log mode change failed: sink unavailable");return false;}
    }
}

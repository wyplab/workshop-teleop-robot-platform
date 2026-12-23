#pragma once
#include "FlvRecorder.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>
#include <utility>

// One writer owns one FLV stream. On saturation finish the accepted prefix,
// never resume a corrupt GOP and never hold the session lock across disk I/O.
class AsyncRecorder {
    struct Item {
        uint8_t type{};
        uint64_t ts{};
        std::shared_ptr<char> data;
        size_t bytes{};
        AmfObjects meta;
    };
    FlvRecorder disk_;
    std::mutex mutex_, lifecycle_;
    std::condition_variable changed_;
    std::deque<Item> fifo_;
    const size_t capacity_;
    size_t pending_=0;
    bool accepting_=false;
    std::atomic<bool> failed_{false};
    std::thread thread_;

    void fail(const char* reason) {
        if (!failed_.exchange(true))
            std::fprintf(stderr, "{\"event\":\"record_gap\",\"reason\":\"%s\"}\n",reason);
        accepting_=false;
        changed_.notify_one();
    }
    void push(Item item) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(!accepting_) return;
        if(fifo_.size()>=512 || item.bytes>capacity_-pending_) {
            fail("backpressure");
            return;
        }
        pending_+=item.bytes;
        fifo_.push_back(std::move(item));
        changed_.notify_one();
    }
    void drain() {
        for (;;) {
            Item item;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                changed_.wait(lock,[&]{return !fifo_.empty() || !accepting_;});
                if(fifo_.empty()) break;
                item=std::move(fifo_.front());
                fifo_.pop_front();
                pending_-=item.bytes;
            }
            if(item.data) disk_.WriteMediaPacket(item.type,item.ts,item.data.get(),uint32_t(item.bytes));
            else disk_.WriteMetaData(std::move(item.meta));
            if(!disk_.IsOpen() || disk_.Failed()) {
                std::lock_guard<std::mutex> lock(mutex_);
                fail("write");
                fifo_.clear(); pending_=0;
                break;
            }
        }
        disk_.Close();
        if(disk_.Failed()) {
            std::lock_guard<std::mutex> lock(mutex_);
            fail("finalize");
        }
    }
public:
    explicit AsyncRecorder(size_t capacity=16u*1024*1024):capacity_(capacity){}
    ~AsyncRecorder(){ Close(); }
    bool Failed() const {return failed_.load();}
    bool Open(const std::string& path,uint64_t ms) {
        std::lock_guard<std::mutex> life(lifecycle_);
        std::lock_guard<std::mutex> lock(mutex_);
        if(thread_.joinable() || failed_) return false;
        if(!disk_.Open(path,ms)) {fail("open");return false;}
        accepting_=true;
        try { thread_=std::thread([this]{drain();}); }
        catch(...) { fail("worker"); disk_.Close(); return false; }
        return true;
    }
    void Close() {
        std::lock_guard<std::mutex> life(lifecycle_);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            accepting_=false;
            changed_.notify_one();
        }
        if(thread_.joinable()) thread_.join();
    }
    void WriteMediaPacket(uint8_t type,uint64_t ts,std::shared_ptr<char> data,uint32_t bytes) {
        if(data && bytes) push({type,ts,std::move(data),bytes,{}});
    }
    void WriteMetaData(AmfObjects meta) {
        Item item;
        for(auto& kv:meta)
            item.bytes+=sizeof(kv)+kv.first.size()+kv.second.amf_string.size();
        item.meta=std::move(meta);
        push(std::move(item));
    }
};

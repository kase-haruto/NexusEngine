#include "ConsoleLogSink.h"

#include <array>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <utility>

#include "LogTextFormatter.h"

namespace NexusEngine {
    namespace {
        void WriteText(const std::string& text, FILE* stream) noexcept {
            static_cast<void>(std::fwrite(text.data(), sizeof(char), text.size(), stream));
        }
    }

    class ConsoleLogSink::Impl final {
    public:
        ~Impl() noexcept {
            if (worker_.joinable()) {
                {
                    std::scoped_lock lock(queueMutex_);
                    stopping_ = true;
                }
                changed_.notify_one();
                worker_.join();
            }
        }

        void Write(const LogRecord& record, std::string& text) {
            // 同期出力と FIFO への登録を直列化する。ワーカーはこのロックを取らない。
            std::scoped_lock producerLock(producerMutex_);
            constexpr size_t maxQueuedTextBytes = 16 * 1024;
            if (record.level == LogLevel::Info && record.category == "Game" &&
                text.size() <= maxQueuedTextBytes && StartWorker()) {
                std::unique_lock lock(queueMutex_);
                // 満杯時は背圧をかける。古い行を捨てたり同期出力で追い越したりしない。
                changed_.wait(lock, [&] { return count_ < queue_.size(); });
                queue_[(first_ + count_) % queue_.size()] = std::move(text);
                ++count_;
                lock.unlock();
                changed_.notify_one();
                return;
            }

            if (worker_.joinable()) {
                std::unique_lock lock(queueMutex_);
                // stdout と stderr のいずれでも、先の行とその flush が済んでから同期出力する。
                changed_.wait(lock, [&] { return count_ == 0 && !writing_; });
            }
            FILE* const stream = record.level >= LogLevel::Error ? stderr : stdout;
            WriteText(text, stream);
            static_cast<void>(std::fflush(stream));
        }

    private:
        bool StartWorker() noexcept {
            if (!worker_.joinable() && !startFailed_) {
                try {
                    worker_ = std::thread([this] { Drain(); });
                } catch (...) {
                    startFailed_ = true;
                }
            }
            return worker_.joinable();
        }

        void Drain() {
            std::array<std::string, 16> batch;
            for (;;) {
                size_t written = 0;
                {
                    std::unique_lock lock(queueMutex_);
                    changed_.wait(lock, [&] { return count_ != 0 || stopping_; });
                    if (count_ == 0) {
                        return;
                    }
                    writing_ = true;
                    while (written < batch.size() && count_ != 0) {
                        batch[written++] = std::move(queue_[first_]);
                        first_ = (first_ + 1) % queue_.size();
                        --count_;
                    }
                }
                changed_.notify_all();

                // 長い書き込み中も登録を止めないようにし、まとめて一度だけ flush する。
                for (size_t index = 0; index < written; ++index) {
                    WriteText(batch[index], stdout);
                }
                static_cast<void>(std::fflush(stdout));

                {
                    std::scoped_lock lock(queueMutex_);
                    writing_ = false;
                }
                changed_.notify_all();
            }
        }

        std::mutex producerMutex_;
        std::mutex queueMutex_;
        std::condition_variable changed_;
        std::array<std::string, 256> queue_;
        size_t first_ = 0;
        size_t count_ = 0;
        bool stopping_ = false;
        bool startFailed_ = false;
        bool writing_ = false;
        std::thread worker_;
    };

    ConsoleLogSink::ConsoleLogSink() noexcept {
        try {
            impl_ = std::make_unique<Impl>();
        } catch (...) {
            // 補助状態を確保できない場合も同期出力を使う。
        }
    }

    ConsoleLogSink::~ConsoleLogSink() noexcept = default;

    void ConsoleLogSink::Write(const LogRecord& record) noexcept {
        try {
            // LogRecord の string_view は呼び出し中だけ有効なので、整形済みの所有文字列を渡す。
            auto text = FormatLogRecord(record);
            if (impl_) {
                impl_->Write(record, text);
                return;
            }
            FILE* const stream = record.level >= LogLevel::Error ? stderr : stdout;
            WriteText(text, stream);
            static_cast<void>(std::fflush(stream));
        } catch (...) {
            // ログ出力失敗をエンジン本体へ伝播させない。
        }
    }
} // namespace NexusEngine

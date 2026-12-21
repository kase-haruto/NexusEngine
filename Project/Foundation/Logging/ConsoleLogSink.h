#pragma once

#include <memory>

// engine
#include "ILogSink.h"

namespace NexusEngine {

	/*-----------------------------------------------------------------------------------------
	 * ConsoleLogSink
	 * - 整形したログを標準出力または標準エラーへ出力する
	 * - Windows固有のデバッグ出力は管理しない
	 *---------------------------------------------------------------------------------------*/
	class ConsoleLogSink final : public ILogSink {
	public:
        ConsoleLogSink() noexcept;
        ~ConsoleLogSink() noexcept override;
		void Write(const LogRecord& record) noexcept override;

    private:
        class Impl;
        std::unique_ptr<Impl> impl_;
	};

} // namespace NexusEngine

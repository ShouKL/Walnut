#include "Log.h"

#include "spdlog/sinks/stdout_color_sinks.h"
#include "spdlog/sinks/base_sink.h"
#include <Windows.h>
#include "spdlog/sinks/basic_file_sink.h"

#include <filesystem>

#define WL_HAS_CONSOLE !WL_DIST

namespace Walnut {

	// 输出到 VS「输出」窗口的 sink：把 UTF-8 转成宽字符再发，
	// 否则 VS 按 ANSI 解码 UTF-8 中文就是乱码。
	class VSOutputSink : public spdlog::sinks::base_sink<std::mutex>
	{
	protected:
		void sink_it_(const spdlog::details::log_msg &msg) override
		{
			spdlog::memory_buf_t buf;
			formatter_->format(msg, buf);
			const std::string text(buf.data(), buf.size());

			const int len = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
			if (len <= 0)
				return;

			std::wstring wide((size_t)len, L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), wide.data(), len);
			wide += L"\r\n";
			OutputDebugStringW(wide.c_str());
		}

		void flush_() override {}
	};

	std::shared_ptr<spdlog::logger> Log::s_CoreLogger;
	std::shared_ptr<spdlog::logger> Log::s_ClientLogger;

	void Log::Init()
	{
		// Create "logs" directory if doesn't exist
		// 控制台按 UTF-8 输出，否则中文日志在 cmd / VS 控制台里是乱码
		if (GetConsoleWindow())
			SetConsoleOutputCP(CP_UTF8);

		std::string logsDirectory = "logs";
		if (!std::filesystem::exists(logsDirectory))
			std::filesystem::create_directories(logsDirectory);

		std::vector<spdlog::sink_ptr> hazelSinks =
		{
			std::make_shared<spdlog::sinks::basic_file_sink_mt>("logs/HAZEL.log", true),
#if WL_HAS_CONSOLE
			std::make_shared<spdlog::sinks::stdout_color_sink_mt>(),
			std::make_shared<VSOutputSink>()
#endif
		};

		std::vector<spdlog::sink_ptr> appSinks =
		{
			std::make_shared<spdlog::sinks::basic_file_sink_mt>("logs/APP.log", true),
#if WL_HAS_CONSOLE
			std::make_shared<spdlog::sinks::stdout_color_sink_mt>(),
			std::make_shared<VSOutputSink>()
#endif
		};

		hazelSinks[0]->set_pattern("[%T] [%l] %n: %v");
		appSinks[0]->set_pattern("[%T] [%l] %n: %v");

#if WL_HAS_CONSOLE
		hazelSinks[1]->set_pattern("%^[%T] %n: %v%$");
		appSinks[1]->set_pattern("%^[%T] %n: %v%$");
		hazelSinks[2]->set_pattern("[%T] %n: %v");
		appSinks[2]->set_pattern("[%T] %n: %v");
#endif

		// --- UI log panel sink (ImGuiLogSink) added per the Hazel article pattern ---
		auto imguiSink = std::make_shared<ImGuiLogSinkMt>();
		imguiSink->set_pattern("[%T] %n: %v");  // plain text, no ANSI — colour via ImGui
		appSinks.push_back(imguiSink);

		s_CoreLogger = std::make_shared<spdlog::logger>("WALNUT", hazelSinks.begin(), hazelSinks.end());
		s_CoreLogger->set_level(spdlog::level::trace);
		s_CoreLogger->flush_on(spdlog::level::trace);

		s_ClientLogger = std::make_shared<spdlog::logger>("APP", appSinks.begin(), appSinks.end());
		s_ClientLogger->set_level(spdlog::level::trace);
		s_ClientLogger->flush_on(spdlog::level::trace);
	}

	void Log::Shutdown()
	{
		s_ClientLogger.reset();
		s_CoreLogger.reset();
		spdlog::drop_all();
	}

}

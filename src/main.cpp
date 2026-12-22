#include "PCH.h"

#include "FeedingAnimator.h"
#include "GoreScanner.h"
#include "Settings.h"

#include <spdlog/sinks/basic_file_sink.h>

namespace
{
	std::atomic<bool> g_tickPending{ false };
	std::atomic<bool> g_tickerRunning{ false };
	std::atomic<bool> g_worldReady{ false };
	double            g_lastTick{ 0.0 };

	void SetupLog() noexcept
	{
		try {
			const auto dir = SKSE::log::log_directory();
			if (!dir) {
				return;
			}
			auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
				(*dir / "SkyrimDecomposers.log").string(), true);
			auto logger = std::make_shared<spdlog::logger>("CF", sink);
			logger->set_level(spdlog::level::debug);
			logger->flush_on(spdlog::level::debug);
			spdlog::set_default_logger(logger);
		} catch (...) {
		}
	}

	[[nodiscard]] bool WorldNotReady() noexcept
	{
		if (!g_worldReady.load(std::memory_order_relaxed)) {
			return true;
		}
		if (auto* ui = RE::UI::GetSingleton()) {
			if (ui->IsMenuOpen("LoadingMenu") || ui->IsMenuOpen("MainMenu")) {
				return true;
			}
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		return !player || !player->GetParentCell();
	}

	void TickOnce() noexcept
	{
		try {
			if (WorldNotReady()) {
				g_lastTick = CF::NowSeconds();
				return;
			}
			const double now = CF::NowSeconds();
			if (now - g_lastTick > 0.5) {
				g_lastTick = now;
			}
			g_lastTick = now;

			if (!CF::Settings::Get().enabled) {
				return;
			}
			// 1) discover existing MC gore REFRs & finalize consumed ones
			CF::GoreScanner::Get().Tick(now);
			// 2) beasts nibble them down, piece by piece
			CF::FeedingAnimator::Get().Tick(now);
		} catch (...) {
			spdlog::error("[CF] tick 抛出异常 - 跳过本帧");
		}
	}

	void QueueTick() noexcept
	{
		if (g_tickPending.exchange(true, std::memory_order_relaxed)) {
			return;
		}
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			g_tickPending.store(false, std::memory_order_relaxed);
			return;
		}
		tasks->AddTask([] {
			g_tickPending.store(false, std::memory_order_relaxed);
			TickOnce();
		});
	}

	// Independent poster thread: never re-queue from inside ProcessTasks
	// (that holds the queue read lock; AddTask there self-deadlocks).
	void StartTicker() noexcept
	{
		if (g_tickerRunning.exchange(true, std::memory_order_relaxed)) {
			return;
		}
		std::thread([] {
			while (g_tickerRunning.load(std::memory_order_relaxed)) {
				std::this_thread::sleep_for(std::chrono::milliseconds(16));
				QueueTick();
			}
		}).detach();
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}
		try {
			switch (a_msg->type) {
			case SKSE::MessagingInterface::kDataLoaded:
				CF::Settings::Get().Load();
				CF::GoreScanner::Get().Install();
				CF::FeedingAnimator::Get().Install();
				StartTicker();
				spdlog::info("[CF] 已解析 {} 个 MC 碎肉 FormID（v0.2 扫描真实模型）",
					CF::GoreScanner::Get().KnownFormCount());
				break;

			case SKSE::MessagingInterface::kPreLoadGame:
				g_worldReady.store(false, std::memory_order_relaxed);
				CF::GoreScanner::Get().Reset();
				CF::FeedingAnimator::Get().Reset();
				break;

			case SKSE::MessagingInterface::kNewGame:
			case SKSE::MessagingInterface::kPostLoadGame:
				g_worldReady.store(true, std::memory_order_relaxed);
				g_lastTick = CF::NowSeconds();
				break;

			default:
				break;
			}
		} catch (...) {
			spdlog::error("[CF] 消息处理异常（type {}）", static_cast<int>(a_msg->type));
		}
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		try {
			CF::GoreScanner::Get().Reset();
			CF::FeedingAnimator::Get().Reset();
		} catch (...) {
			spdlog::error("[CF] 回滚回调异常");
		}
	}
}

SKSEPluginInfo(
	.Version = REL::Version{ 0, 2, 0, 0 },
	.Name = "天际的分解者",
	.Author = "Icarus",
	.RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary);

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();

	spdlog::info("天际的分解者 (SkyrimDecomposers) 0.2.0 loaded - Skyrim AE 1.6.1170");

	if (auto* serial = SKSE::GetSerializationInterface()) {
		serial->SetUniqueID('CRFE');
		serial->SetRevertCallback(OnRevert);
	}

	if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
		spdlog::error("[CF] 消息监听注册失败");
	}

	return true;
}

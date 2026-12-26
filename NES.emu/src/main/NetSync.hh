#pragma once

/*  局域网联机帧同步（预测回滚）共享状态与协议常量。
    被 Main.cc（system 模块实现单元，全局模块片段 include）
    与 EmuMenuViews.cc（普通 TU）共同包含。全部使用普通符号，不做模块归属。 */

#include <cstdint>
#include <cstddef>
#include <span>
#include <cstring>
#include <array>
#include <vector>
#include <string>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <algorithm>
#include <chrono>

namespace EmuEx::NetSync
{

enum State : uint8_t
{
	NONE = 0,          // 未联机同步
	HOST_SEND_STATE,   // 房主：下一帧开头发送完整存档
	HOST_WAIT_ACK,     // 房主：等客机载入完成
	HOST_SEND_GO,      // 房主：ACK 已到，下一帧开头清帧号并发 GO
	CLIENT_WAIT_STATE, // 客机：等房主发来存档
	CLIENT_LOAD_STATE, // 客机：存档收齐，等 runFrame 载入
	CLIENT_WAIT_GO,    // 客机：载入完成，等房主 GO
	RUNNING,           // 同步运行中
};

// 同步报文类型（与现有 MSG_CHAT=0x11, MSG_PING=0x12, MSG_PONG=0x13 不冲突）
constexpr uint8_t PKT_INPUT_BATCH = 0x10; // 双向：[baseFrame u32][in0 u8][in1 u8]（每 2 帧一次）
constexpr uint8_t PKT_STATE_BEGIN = 0x20; // 房主→客机：[total u32]
constexpr uint8_t PKT_STATE_CHUNK = 0x21; // 房主→客机：[offset u32][data...]
constexpr uint8_t PKT_STATE_ACK   = 0x22; // 客机→房主：空
constexpr uint8_t PKT_GO          = 0x23; // 房主→客机：空
constexpr uint8_t PKT_CHEATS      = 0x24; // 房主→客机：作弊列表快照（重同步前发送）
constexpr uint8_t PKT_SYNC_CHK    = 0x25; // 房主→客机：[frame u32][crc32 u32] 周期状态校验
constexpr uint8_t PKT_SYNC_REQ    = 0x26; // 客机→房主：[frame u32] 校验不一致请求重同步
constexpr uint8_t PKT_LUA        = 0x27; // 房主→客机：[active u8][nameLen u16][name][srcLen u32][source]
constexpr uint32_t LUA_INPUT_DELAY = 4;  // Lua 脚本运行时输入延迟帧数（锁步模式，不预测/不回滚）

constexpr uint32_t RING_SIZE = 128;       // 输入历史环（帧号取模）
constexpr uint32_t SNAP_COUNT = 24;       // 偶数帧快照槽数（每2帧存1个，覆盖 48 帧回滚窗口）
constexpr uint32_t STATE_CHUNK_SIZE = 16384;

struct Shared
{
	std::mutex mtx;
	std::condition_variable cv;
	State state{NONE};
	bool isHost{false};
	bool connected{false};
	std::atomic<bool> active{false};      // 同步期间：输入线程不得直接改 padData
	std::atomic<bool> netplayMode{false}; // 联机模式（开房/加入/连接中）：禁本机2P与变速选项

	uint32_t curFrame{}; // 下一个要模拟的帧号
	std::array<uint8_t, RING_SIZE> localIn{};
	std::array<uint8_t, RING_SIZE> remoteIn{};
	std::array<uint8_t, RING_SIZE> remoteUsed{};
	std::array<uint8_t, RING_SIZE> remoteHave{};
	std::array<uint32_t, RING_SIZE> remoteTag{};
	uint8_t lastRemoteInput{};

	bool needRollback{};
	uint32_t rollbackFrame{};

	std::vector<uint8_t> stateData;
	uint32_t stateTotal{};
	uint32_t stateGot{};
	bool stateReady{};
	std::vector<uint8_t> pendingCheats; // 客机：收到房主的作弊列表，等帧边界应用
	bool pendingCheatsReady{};
	bool luaActive{};                 // 当前有 Lua 脚本
	std::string luaName;
	std::vector<uint8_t> luaSource;
	std::vector<uint8_t> pendingLua;  // 客机：收到房主的 Lua 脚本，等帧边界应用
	bool pendingLuaReady{};

	// 周期状态校验 / 最终帧追踪
	uint32_t finalizedUpTo{};   // [0, finalizedUpTo) 帧的真实输入全部到齐，状态已最终确定
	uint32_t lastChkSentFrame{}; // 房主上次发送校验的帧号
	static constexpr int CHK_SLOTS = 8;
	std::array<uint32_t, CHK_SLOTS> chkFrame{};
	std::array<uint32_t, CHK_SLOTS> chkCrc{};
	int chkCount{};
	std::array<uint32_t, SNAP_COUNT> snapLen{}; // 每个快照槽的实际有效字节数

	uint32_t snapSize{};
	std::vector<uint8_t> snapshots;
	uint32_t rollbacks{};
};

extern Shared shared;

// 在 EmuMenuViews.cc 实现
bool sendPacket(uint8_t type, const void *data, size_t size);
void onConnected(bool isHost);
void onDisconnected();
void onPacket(uint8_t type, const std::string &payload);
void requestHostResync();   // 房主：请求重新对齐（发作弊+存档+GO）
void hostCheatsChanged();   // 房主作弊变更：触发重同步
void sendCheatsSnapshot();  // 房主：发送当前作弊列表（HOST_SEND_STATE 内调用）
void applyCheatsPayload(const std::vector<uint8_t> &data); // 客机：应用房主作弊列表（模拟线程）
void abortConnection(); // 同步失败/超时：关闭当前连接（常驻状态由 EmuMenuViews.cc 维护）
void sendLuaSnapshot(); // 房主：发作弊后发 Lua 脚本快照（HOST_SEND_STATE 内调用）
void applyLuaPayload(const std::vector<uint8_t> &data); // 客机：应用房主 Lua 脚本（模拟线程）
bool loadLuaScript(bool active, const std::vector<uint8_t> &source); // 停止并重载脚本（模拟线程/挂起时调用）
void clearLuaScriptState(); // 关闭/切换游戏时清空脚本状态
bool keepLanOnLoad(); // 正在加入房间加载下载的 ROM 时，不要关闭联机连接

}

/*  This file is part of NES.emu.

	NES.emu is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 3 of the License, or
	(at your option) any later version.

	NES.emu is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with NES.emu.  If not, see <http://www.gnu.org/licenses/> */

module;
#include <fceu/driver.h>
#include <fceu/fceu.h>
#include <fceu/ppu.h>
#include <fceu/fds.h>
#include <fceu/input.h>
#include <fceu/cart.h>
#include <fceu/video.h>
#include <fceu/sound.h>
#include <fceu/x6502.h>
#include <fceu/palette.h>
#include <fceu/state.h>
#include <fceu/utils/crc32.h>
#include "LanChat.hh" // initLanChat 为普通符号（定义在 EmuMenuViews.cc）
#undef PS
#include "NetSync.hh" // 联机帧同步共享状态（普通符号）
#include <fceu/fceulua.h>
#include "LuaSupport.hh"
#include "Tas.hh"
#include <cstdio>

module system;
import io;

extern "C++"
{
	void ApplyDeemphasisComplete(pal* pal512);
	void FCEU_setDefaultPalettePtr(pal*);
	void ApplyIPS(FILE* ips, FCEUFILE*);
	FCEUGI* FCEUI_LoadGameWithFileVirtual(FCEUFILE*, const char* name, int OverwriteVidMode, bool silent);
}

namespace EmuEx
{

NesSystem::NesSystem(ApplicationContext ctx):
	EmuSystem{ctx}
{
	XBuf = XBufData;
	XBackBuf = XBufData;
	backupSavestates = false;
	if(!FCEUI_Initialize())
	{
		throw std::runtime_error{"FCEUI 初始化出错"};
	}
}

extern "C++" std::string_view EmuSystem::shortSystemName() const { return "FC-NES"; }
extern "C++" std::string_view EmuSystem::systemName() const { return "Famicom (Nintendo Entertainment System)"; }

void NesSystem::reset(EmuApp &app, ResetMode mode)
{
	assume(hasContent());
	if(mode == ResetMode::HARD)
		FCEUI_PowerNES();
	else
		FCEUI_ResetNES();
}

FS::FileString NesSystem::stateFilename(int slot, std::string_view name) const
{
	if(slot < 0)
		return format<FS::FileString>("{}.fcs", name);
	if(slot < 10)
		return format<FS::FileString>("{}.fc{}", name, char('0' + slot));
	return format<FS::FileString>("{}.fc{}", name, slot);
}

void NesSystem::readState(EmuApp &app, std::span<uint8_t> buff)
{
	NesTas::beforeLoadState(); // 只读播放 FM2 时读档会停止播放
	EmuFileIO memFile{buff};
	bool ok = FCEUSS_LoadFP(&memFile, SSLOADPARAM_NOBACKUP);
	NesTas::afterLoadState(); // 可读写播放读档后已转为录制：刷新标签/表格
	if(!ok)
		throw std::runtime_error("状态数据无效");
}

size_t NesSystem::writeState(std::span<uint8_t> buff, SaveStateFlags flags)
{
	assume(buff.size() >= saveStateSize);
	EmuFileIO memFile{buff};
	FCEUSS_SaveMS(&memFile, -1);
	return memFile.ftell();
}

void NesSystem::loadBackupMemory(EmuApp &app)
{
	if(isFDS)
	{
		FCEU_FDSReadModifiedDisk();
	}
	else if(currCartInfo)
	{
		FCEU_LoadGameSave(currCartInfo);
	}
}

void NesSystem::onFlushBackupMemory(EmuApp &, BackupMemoryDirtyFlags)
{
	if(isFDS)
	{
		FCEU_FDSWriteModifiedDisk();
	}
	else if(currCartInfo)
	{
		FCEU_SaveGameSave(currCartInfo);
	}
}

WallClockTimePoint NesSystem::backupMemoryLastWriteTime(const EmuApp &app) const
{
	return appContext().fileUriLastWriteTime(
		app.contentSaveFilePath(isFDS ? ".fds.sav" : ".sav").c_str());
}

void NesSystem::closeSystem()
{
	// 关闭游戏：关掉联机房间，恢复 pause 相关默认值（加入房间下载 ROM 时保留连接）
	if(!NetSync::keepLanOnLoad())
		shutdownLanRoom(EmuApp::get(appContext()));
	NesTas::onCloseSystem();
	FCEUI_CloseGame();
	fdsIsAccessing = false;
}

void NesSystem::setDefaultPalette(IO &io)
{
	auto colors = io.read(std::span<pal>{defaultPal}).items;
	if(colors < 64)
	{
		log.error("skipped palette with only {} colors", colors);
		return;
	}
	if(colors != 512)
	{
		ApplyDeemphasisComplete(defaultPal.data());
	}
	FCEU_setDefaultPalettePtr(defaultPal.data());
}

void NesSystem::setDefaultPalette(ApplicationContext ctx, CStringView palPath)
{
	if(palPath.empty())
	{
		FCEU_setDefaultPalettePtr(nullptr);
		return;
	}
	try
	{
		log.info("setting default palette with path:{}", palPath);
		if(palPath[0] != '/' && !isUri(palPath))
		{
			// load as asset
			IO io = ctx.openAsset(FS::pathString("palette", palPath), {.accessHint = IOAccessHint::All});
			setDefaultPalette(io);
		}
		else
		{
			IO io = ctx.openFileUri(palPath, {.accessHint = IOAccessHint::All});
			setDefaultPalette(io);
		}
	}
	catch(...)
	{
		FCEU_setDefaultPalettePtr(nullptr);
	}
}

void NesSystem::cacheUsingZapper()
{
	assume(GameInfo);
	for(const auto &p : joyports)
	{
		if(p.type == SI_ZAPPER)
		{
			usingZapper = true;
			return;
		}
	}
	usingZapper = GameInfo->inputfc == SIFC_SHADOW;
}

static const char* fceuInputToStr(int input)
{
	switch(input)
	{
		case SI_UNSET: return "未设置";
		case SI_GAMEPAD: return "手柄";
		case SI_ZAPPER: return "光枪";
		case SI_NONE: return "无";
		default: unreachable();
	}
}

void NesSystem::setupNESFourScore()
{
	if(!GameInfo)
		return;
	if(!usingZapper)
	{
		if(optionFourScore)
			log.info("attaching four score");
		FCEUI_SetInputFourscore(optionFourScore);
	}
	else
		FCEUI_SetInputFourscore(0);
}

VideoSystem NesSystem::videoSystem() const
{
	return PAL || dendy ? VideoSystem::PAL : VideoSystem::NATIVE_NTSC;
}

double NesSystem::videoAspectRatioScale() const
{
	double horizontalCropScaler = 240. / 256.; // cropped width / full pixel width
	double baseLines = 224.;
	assume(optionVisibleVideoLines != 0);
	double lineAspectScaler = baseLines / optionVisibleVideoLines;
	return (optionCorrectLineAspect ? lineAspectScaler : 1.)
		* (optionHorizontalVideoCrop ? horizontalCropScaler : 1.);
}

void NesSystem::setupNESInputPorts()
{
	if(!GameInfo)
		return;
	for(auto &&[i, dev] : enumerate(std::array{inputPort1.value(), inputPort2.value()}))
	{
		if(dev == SI_UNSET) // user didn't specify device, go with auto settings
			connectNESInput(i, GameInfo->input[i] == SI_UNSET ? SI_GAMEPAD : GameInfo->input[i]);
		else
			connectNESInput(i, dev);
		log.info("attached {} to port {}{}", fceuInputToStr(joyports[i].type), i, dev == SI_UNSET ? " (auto)" : "");
	}
	if(GameInfo->inputfc == SIFC_HYPERSHOT)
	{
		FCEUI_SetInputFC(SIFC_HYPERSHOT, &fcExtData, 0);
	}
	else if(GameInfo->inputfc == SIFC_SHADOW)
	{
		FCEUI_SetInputFC(SIFC_SHADOW, &zapperData, 0);
	}
	else
	{
		FCEUI_SetInputFC(SIFC_NONE, nullptr, 0);
	}
	cacheUsingZapper();
	setupNESFourScore();
}

const char *regionToStr(int region)
{
	switch(region)
	{
		case 0: return "NTSC";
		case 1: return "PAL";
		case 2: return "Dendy";
	}
	return "未知";
}

static int regionFromName(std::string_view name)
{
	if(containsAny(name, "(E)", "(e)", "(EU)", "(Europe)", "(PAL)",
		"(F)", "(f)", "(G)", "(g)", "(I)", "(i)"))
	{
		return 1; // PAL
	}
	else if(containsAny(name, "(RU)", "(ru)"))
	{
		return 2; // Dendy
	}
	return 0; // NTSC
}

void setRegion(int region, int defaultRegion, int detectedRegion)
{
	if(region)
	{
		NesSystem::log.info("Forced region:{}", regionToStr(region - 1));
		FCEUI_SetRegion(region - 1, false);
	}
	else if(defaultRegion)
	{
		NesSystem::log.info("Forced region (Default):{}", regionToStr(defaultRegion - 1));
		FCEUI_SetRegion(defaultRegion - 1, false);
	}
	else
	{
		NesSystem::log.info("Detected region:{}", regionToStr(detectedRegion));
		FCEUI_SetRegion(detectedRegion, false);
	}
}

void NesSystem::loadContent(IO &io, EmuSystemCreateParams, OnLoadProgressDelegate)
{
	auto ioStream = new EmuFileIO(io);
	auto file = new FCEUFILE();
	file->filename = contentFileName();
	file->archiveIndex = -1;
	file->stream = ioStream;
	file->size = ioStream->size();
	if(auto ipsFile = FileUtils::fopenUri(appContext(), userFilePath(patchesDir, ".ips"), "r");
		ipsFile)
	{
		ApplyIPS(ipsFile, file);
	}
	if(!FCEUI_LoadGameWithFileVirtual(file, contentFileName().data(), 0, false))
	{
		if(loaderErrorString.size())
			throw std::runtime_error(std::exchange(loaderErrorString, {}));
		else
			throw std::runtime_error("加载游戏出错");
	}
	autoDetectedRegion = regionFromName(contentFileName());
	setRegion(optionVideoSystem, optionDefaultVideoSystem, autoDetectedRegion);
	setupNESInputPorts();
	EMUFILE_MEMORY stateMemFile;
	FCEUSS_SaveMS(&stateMemFile, 0);
	saveStateSize = stateMemFile.get_vec()->size();
	// 打开（切换）游戏：关掉上一个联机房间，恢复 Pause if Unfocused = on
	if(!NetSync::keepLanOnLoad())
		shutdownLanRoom(EmuApp::get(appContext()));
	// 注册聊天按钮回调（此时主窗口/ViewController 已就绪；NesApp 构造时窗口还不存在会崩）
	initLanChat(EmuApp::get(appContext()));
	NesTas::initTas(EmuApp::get(appContext()));
}

bool NesSystem::onVideoRenderFormatChange(EmuVideo &video, PixelFormat fmt)
{
	pixFmt = fmt;
	updateVideoPixmap(video, optionHorizontalVideoCrop, optionVisibleVideoLines);
	FCEU_ResetPalette();
	return true;
}

void NesSystem::configAudioRate(FrameRate outputFrameRate, int outputRate)
{
	uint32 mixRate = std::round(audioMixRate(outputRate, outputFrameRate));
	if(FSettings.SndRate == mixRate)
		return;
	log.info("set sound mix rate:{}", (int)mixRate);
	FCEUI_Sound(mixRate);
}

void emulateSound(EmuAudio *audio)
{
	static constexpr size_t maxAudioFrames = 1024;
	int32 sound[maxAudioFrames];
	auto frames = FlushEmulateSound(sound);
	soundtimestamp = 0;
	//log.debug("{} frames", frames);
	assume(frames <= maxAudioFrames);
	if(audio)
	{
		int16 sound16[maxAudioFrames];
		copy_n(sound, maxAudioFrames, sound16);
		audio->writeFrames(sound16, frames);
	}
	static int tasDbgFrame = 0;
	bool movieActive = NesTas::isMovieActive();
	if(movieActive && (tasDbgFrame < 30 || tasDbgFrame % 300 == 0))
	{
		FILE *f = ::fopen("/sdcard/Exagear/nes.emu/tas_debug.log", "a");
		if(f)
		{
			::fprintf(f, "emuSound f=%d frames=%d audio=%d enabled=%d vol=%.2f sndRate=%u soundVol=%d\n",
				tasDbgFrame, frames, audio ? 1 : 0, audio ? (int)audio->isEnabled() : -1,
				audio ? audio->volume() : -1.f, (unsigned)FSettings.SndRate, FSettings.SoundVolume);
			::fclose(f);
		}
	}
	if(movieActive)
		tasDbgFrame++;
	else
		tasDbgFrame = 0;
}

void NesSystem::updateVideoPixmap(EmuVideo &video, bool horizontalCrop, int lines)
{
	int xPixels = horizontalCrop ? 240 : 256;
	video.setFormat({{xPixels, lines}, pixFmt});
}

void NesSystem::renderVideo(EmuSystemTaskContext taskCtx, EmuVideo &video, uint8 *buf)
{
	#ifdef _S9XLUA_H
	FCEU_LuaGui(buf); // 叠加 FCEUX Lua 脚本的 gui.* 绘制
	#endif
	auto img = video.startFrame(taskCtx);
	auto pix = img.pixmap();
	PixmapView ppuPix{{{256, 256}, PixelFmtI8}, buf};
	int xStart = pix.w() == 256 ? 0 : 8;
	int yStart = optionStartVideoLine;
	auto ppuPixRegion = ppuPix.subView({xStart, yStart}, pix.size());
	assume(pix.size() == ppuPixRegion.size());
	if(pix.format() == PixelFmtRGB565)
	{
		pix.writeTransformed([&](uint8 p){ return nativeCol.col16[p]; }, ppuPixRegion);
	}
	else
	{
		assume(pix.format().bytesPerPixel() == 4);
		pix.writeTransformed([&](uint8 p){ return nativeCol.col32[p]; }, ppuPixRegion);
	}
	img.endFrame();
}

// ===================== 联机帧同步（预测回滚） =====================
namespace
{

// 单机模式：从物理按键状态计算 padData（含 L+R 过滤），每个玩家 8 位
uint32_t nesSoloPadData(const NesSystem &sys)
{
	uint32_t eff = sys.physicalPadData;
	if(sys.optionLRAction == 1)
	{
		constexpr uint32_t LR_MASK = 0x40u | 0x80u;
		for(int p = 0; p < 4; p++)
		{
			auto shift = (uint32_t)p * 8;
			if(((eff >> shift) & LR_MASK) == LR_MASK)
				eff &= ~(LR_MASK << shift);
		}
	}
	return eff;
}

// 本地玩家（P1 控制器）这一帧的输入字节
uint8_t nesLocalInputByte(const NesSystem &sys)
{
	uint8_t b = uint8_t(sys.physicalPadData & 0xFF);
	if(sys.optionLRAction == 1 && (b & 0xC0) == 0xC0)
		b &= uint8_t(~0xC0);
	return b;
}

// 房主：本机输入 = P1，对端输入 = P2；客机：对端 = P1，本机 = P2
uint32_t nesCombinePad(const NetSync::Shared &s, uint8_t local, uint8_t remote)
{
	return s.isHost ? (uint32_t(local) | (uint32_t(remote) << 8))
		: (uint32_t(remote) | (uint32_t(local) << 8));
}

// 未压缩存档（大小固定 = saveStateSize）
uint32_t nesSaveStateToBuf(uint8_t *dst, uint32_t cap)
{
	if(!dst || !cap)
		return 0;
	std::span<uint8_t> buff{dst, cap};
	EmuFileIO memFile{buff};
	if(!FCEUSS_SaveMS(&memFile, 0))
		return 0;
	auto n = memFile.ftell();
	return n > 0 && (uint32_t)n <= cap ? (uint32_t)n : 0;
}

bool nesLoadStateFromBuf(const uint8_t *src, uint32_t size)
{
	if(!src || size < 16)
		return false;
	std::span<uint8_t> buff{const_cast<uint8_t*>(src), size};
	EmuFileIO memFile{buff};
	return FCEUSS_LoadFP(&memFile, SSLOADPARAM_NOBACKUP) != 0;
}

uint32_t nesSnapCapacity(uint32_t stateSize)
{
	// 存档大小可能随 mapper/FDS 状态略有变化：预留余量，避免写越界或保存失败
	return stateSize + stateSize / 4 + 4096;
}

void nesSyncResetRun(NetSync::Shared &s, uint32_t stateSize)
{
	s.curFrame = 0;
	s.needRollback = false;
	s.rollbackFrame = 0;
	s.localIn.fill(0);
	s.remoteIn.fill(0);
	s.remoteUsed.fill(0);
	s.remoteHave.fill(0);
	s.remoteTag.fill(0xFFFFFFFFu);
	s.lastRemoteInput = 0;
	s.rollbacks = 0;
	s.finalizedUpTo = 0;
	s.lastChkSentFrame = 0;
	s.chkCount = 0;
	s.snapLen.fill(0);
	uint32_t cap = stateSize ? nesSnapCapacity(stateSize) : 0;
	s.snapSize = cap;
	if(cap)
		s.snapshots.assign(size_t(NetSync::SNAP_COUNT) * cap, 0);
	else
		s.snapshots.clear();
	// Lua 锁步模式下最初 LUA_INPUT_DELAY 帧双方输入固定为 0（发送方从 f+D 帧开始发）
	for(uint32_t k = 0; k < NetSync::LUA_INPUT_DELAY && k < NetSync::RING_SIZE; k++)
	{
		s.localIn[k] = 0;
		s.remoteIn[k] = 0;
		s.remoteHave[k] = 1;
		s.remoteTag[k] = k;
	}
}

// 偶数帧存一次快照（每2帧1份，覆盖 48 帧窗口，开销减半）
void nesSaveSnapshot(NetSync::Shared &s, uint32_t frame)
{
	if((frame & 1) != 0)
		return;
	if(!s.snapSize || s.snapshots.size() < size_t(NetSync::SNAP_COUNT) * s.snapSize)
		return;
	auto slot = (frame >> 1) % NetSync::SNAP_COUNT;
	auto *dst = s.snapshots.data() + size_t(slot) * s.snapSize;
	s.snapLen[slot] = nesSaveStateToBuf(dst, s.snapSize);
}

void nesSyncRunFrame(EmuSystemTaskContext taskCtx, NesSystem &sys, EmuVideo *video, EmuAudio *audio, bool skip)
{
	auto holder = static_cast<NesSystemHolder&>(sys);
	auto &s = NetSync::shared;
	std::unique_lock lk(s.mtx);

	// 仅持锁时调用：同步停止，回单机并断开当前连接
	auto stopSync = [&]()
	{
		s.state = NetSync::NONE;
		s.active = false;
		s.chkCount = 0;
		auto &ema = EmuApp::get(sys.appContext());
		ema.netplayActive = false;
		ema.netplayHost = false;
		NetSync::abortConnection();
	};

	for(;;)
	{
		bool running = false;
		switch(s.state)
		{
			case NetSync::NONE:
			{
				lk.unlock();
				sys.padData = nesSoloPadData(sys);
				FCEUI_Emulate(taskCtx, holder, video, skip, audio);
				NesTas::syncMovieUi();
				return;
			}
			case NetSync::HOST_SEND_STATE:
			{
				uint32_t cap = nesSnapCapacity((uint32_t)sys.saveStateSize);
				std::vector<uint8_t> data(cap);
				uint32_t n = nesSaveStateToBuf(data.data(), cap);
				if(!n)
				{
					stopSync();
					break;
				}
				data.resize(n);
				uint32_t total = n;
				// 先切到等 ACK 再发：避免对端的 ACK 在发送过程中先到而被忽略
				s.state = NetSync::HOST_WAIT_ACK;
				lk.unlock();
				NetSync::sendCheatsSnapshot(); // 先把当前作弊列表发给客机（在存档前）
				NetSync::sendLuaSnapshot();    // 再发 Lua 脚本快照
				bool ok = NetSync::sendPacket(NetSync::PKT_STATE_BEGIN, &total, 4);
				for(uint32_t off = 0; ok && off < total; off += NetSync::STATE_CHUNK_SIZE)
				{
					uint32_t len = std::min<uint32_t>(NetSync::STATE_CHUNK_SIZE, total - off);
					std::vector<uint8_t> chunk(size_t(4) + len);
					std::memcpy(chunk.data(), &off, 4);
					std::memcpy(chunk.data() + 4, data.data() + off, len);
					ok = NetSync::sendPacket(NetSync::PKT_STATE_CHUNK, chunk.data(), chunk.size());
				}
				lk.lock();
				if(!ok)
					stopSync();
				break;
			}
			case NetSync::HOST_WAIT_ACK:
			{
				bool done = s.cv.wait_for(lk, std::chrono::seconds(10), [&]{ return s.state != NetSync::HOST_WAIT_ACK; });
				if(!done && s.state == NetSync::HOST_WAIT_ACK)
					stopSync();
				break;
			}
			case NetSync::HOST_SEND_GO:
			{
				nesSyncResetRun(s, (uint32_t)sys.saveStateSize);
				bool luaAct = s.luaActive;
				std::vector<uint8_t> luaSrc = s.luaSource;
				lk.unlock();
				NetSync::loadLuaScript(luaAct, luaSrc); // 帧 0 前重载脚本，保证两端 Lua 状态一致
				NetSync::sendPacket(NetSync::PKT_GO, nullptr, 0);
				lk.lock();
				if(s.state == NetSync::HOST_SEND_GO)
					s.state = NetSync::RUNNING;
				break;
			}
			case NetSync::CLIENT_WAIT_STATE:
			{
				bool done = s.cv.wait_for(lk, std::chrono::seconds(15), [&]{ return s.state != NetSync::CLIENT_WAIT_STATE; });
				if(!done && s.state == NetSync::CLIENT_WAIT_STATE)
					stopSync();
				break;
			}
			case NetSync::CLIENT_LOAD_STATE:
			{
				std::vector<uint8_t> data = std::move(s.stateData);
				s.stateData.clear();
				s.stateReady = false;
				std::vector<uint8_t> cheatsPayload;
				if(s.pendingCheatsReady)
				{
					cheatsPayload = std::move(s.pendingCheats);
					s.pendingCheats.clear();
					s.pendingCheatsReady = false;
				}
				std::vector<uint8_t> luaPayload;
				if(s.pendingLuaReady)
				{
					luaPayload = std::move(s.pendingLua);
					s.pendingLua.clear();
					s.pendingLuaReady = false;
				}
				bool ok = false;
				lk.unlock();
				try { ok = nesLoadStateFromBuf(data.data(), (uint32_t)data.size()); } catch(...) { ok = false; }
				lk.lock();
				if(ok)
				{
					nesSyncResetRun(s, (uint32_t)sys.saveStateSize);
					s.state = NetSync::CLIENT_WAIT_GO;
					lk.unlock();
					if(!cheatsPayload.empty())
						NetSync::applyCheatsPayload(cheatsPayload); // 模拟线程帧边界应用主机的作弊列表
					if(!luaPayload.empty())
						NetSync::applyLuaPayload(luaPayload); // 应用主机 Lua 脚本
					NetSync::sendPacket(NetSync::PKT_STATE_ACK, nullptr, 0);
					lk.lock();
				}
				else
				{
					stopSync();
				}
				break;
			}
			case NetSync::CLIENT_WAIT_GO:
			{
				bool done = s.cv.wait_for(lk, std::chrono::seconds(15), [&]{ return s.state != NetSync::CLIENT_WAIT_GO; });
				if(!done && s.state == NetSync::CLIENT_WAIT_GO)
					stopSync();
				break;
			}
			case NetSync::RUNNING:
				running = true;
				break;
			default:
				stopSync();
				break;
		}
		if(!running)
			continue;

		// ===================== RUNNING：处理一帧 =====================
		uint32_t f = s.curFrame;
		const bool luaLockstep = s.luaActive;

		// 1) 回滚：重放期间释放主锁，避免阻塞网络线程（Lua 脚本运行时走锁步模式，不做回滚）
		if(!luaLockstep)
		while(s.needRollback)
		{
			uint32_t R = s.rollbackFrame;
			s.needRollback = false;
			uint32_t snapBase = R & ~1u;
			constexpr uint32_t MAXW = NetSync::SNAP_COUNT * 2;
			if(!(R < f && (f - snapBase) < MAXW && s.snapSize))
				break;
			auto snapSlot = (snapBase >> 1) % NetSync::SNAP_COUNT;
			uint32_t snapLen = s.snapLen[snapSlot];
			if(!snapLen)
				break;
			std::array<uint8_t, MAXW> cLocal{};
			std::array<uint8_t, MAXW> cRemote{};
			std::vector<uint8_t> snapCopy(snapLen);
			std::memcpy(snapCopy.data(), s.snapshots.data() + size_t(snapSlot) * s.snapSize, snapLen);
			for(uint32_t k = snapBase; k < f; k++)
			{
				auto idx = k % NetSync::RING_SIZE;
				auto slot = k - snapBase;
				cLocal[slot] = s.localIn[idx];
				bool have = s.remoteHave[idx] && s.remoteTag[idx] == k;
				cRemote[slot] = have ? s.remoteIn[idx] : s.remoteUsed[idx];
			}
			lk.unlock();
			bool ok = nesLoadStateFromBuf(snapCopy.data(), snapLen);
			if(ok)
			{
				for(uint32_t k = snapBase; k < f; k++)
				{
					auto slot = k - snapBase;
					sys.padData = nesCombinePad(s, cLocal[slot], cRemote[slot]);
					FCEUI_Emulate(taskCtx, holder, nullptr, 0, nullptr);
					nesSaveSnapshot(s, k + 1);
				}
			}
			lk.lock();
			if(ok)
			{
				for(uint32_t k = snapBase; k < f; k++)
				{
					auto idx = k % NetSync::RING_SIZE;
					bool have = s.remoteHave[idx] && s.remoteTag[idx] == k;
					s.remoteUsed[idx] = have ? s.remoteIn[idx] : cRemote[k - snapBase];
				}
				s.rollbacks++;
			}
			if(s.state != NetSync::RUNNING)
				break;
		}
		if(s.state != NetSync::RUNNING)
			continue;

		// 2) 更新“已最终确定”的帧前缀（真实输入全部到齐）
		while(s.finalizedUpTo < f)
		{
			auto idx = s.finalizedUpTo % NetSync::RING_SIZE;
			if(s.remoteHave[idx] && s.remoteTag[idx] == s.finalizedUpTo)
				s.finalizedUpTo++;
			else
				break;
		}

		// 3) 周期状态 CRC 校验（房主发，客机比对；不一致则请求重同步）
		uint8_t chkPayload[8]{};
		bool hasChk = false;
		uint8_t syncReqPayload[4]{};
		bool hasSyncReq = false;
		if(s.isHost)
		{
			if(s.finalizedUpTo >= s.lastChkSentFrame + 60)
			{
				uint32_t chkFrame = (s.finalizedUpTo - 1) & ~1u;
				auto slot = (chkFrame >> 1) % NetSync::SNAP_COUNT;
				uint32_t len = s.snapLen[slot];
				if(chkFrame > s.lastChkSentFrame && len && (f - chkFrame) < NetSync::SNAP_COUNT * 2)
				{
					uint32_t crc = CalcCRC32(0, s.snapshots.data() + size_t(slot) * s.snapSize, len);
					std::memcpy(chkPayload, &chkFrame, 4);
					std::memcpy(chkPayload + 4, &crc, 4);
					hasChk = true;
				}
				s.lastChkSentFrame = chkFrame;
			}
		}
		else if(s.chkCount > 0)
		{
			bool mismatch = false;
			uint32_t mismatchFrame = 0;
			int w = 0;
			for(int i = 0; i < s.chkCount; i++)
			{
				uint32_t cf = s.chkFrame[i];
				uint32_t cc = s.chkCrc[i];
				if(cf >= s.finalizedUpTo)
				{
					s.chkFrame[w] = cf;
					s.chkCrc[w] = cc;
					w++;
					continue;
				}
				if(f - cf >= NetSync::SNAP_COUNT * 2)
					continue; // 太旧，放弃本次校验
				auto slot = (cf >> 1) % NetSync::SNAP_COUNT;
				uint32_t len = s.snapLen[slot];
				if(!len)
					continue;
				uint32_t crc = CalcCRC32(0, s.snapshots.data() + size_t(slot) * s.snapSize, len);
				if(crc != cc)
				{
					mismatch = true;
					mismatchFrame = cf;
					break;
				}
			}
			if(mismatch)
			{
				s.chkCount = 0;
				s.state = NetSync::CLIENT_WAIT_STATE;
				s.needRollback = false;
				std::memcpy(syncReqPayload, &mismatchFrame, 4);
				hasSyncReq = true;
			}
			else
			{
				s.chkCount = w;
			}
		}
		if(s.state != NetSync::RUNNING)
		{
			lk.unlock();
			if(hasSyncReq)
				NetSync::sendPacket(NetSync::PKT_SYNC_REQ, syncReqPayload, 4);
			lk.lock();
			continue;
		}

		// 4) 采样本地输入
		uint8_t sampled = nesLocalInputByte(sys);
		auto idx = f % NetSync::RING_SIZE;
		uint8_t local, remote;
		bool sendBatch = (f & 1) == 1;
		uint8_t batch[6]{};
		if(luaLockstep)
		{
			// Lua 锁步模式：本地输入延迟 LUA_INPUT_DELAY 帧应用；对端输入未到则等待
			constexpr uint32_t D = NetSync::LUA_INPUT_DELAY;
			s.localIn[(f + D) % NetSync::RING_SIZE] = sampled;
			if(!(s.remoteHave[idx] && s.remoteTag[idx] == f))
			{
				auto pred = [&]
				{
					auto i2 = f % NetSync::RING_SIZE;
					return (s.remoteHave[i2] && s.remoteTag[i2] == f) || s.state != NetSync::RUNNING;
				};
				s.cv.wait_for(lk, std::chrono::milliseconds(3000), pred);
				if(s.state != NetSync::RUNNING)
					continue;
				if(!(s.remoteHave[idx] && s.remoteTag[idx] == f))
				{
					stopSync();
					continue;
				}
			}
			local = s.localIn[idx]; // 帧 f 的本地输入（在 f-D 时采样；最初 D 帧为 0）
			remote = s.remoteIn[idx];
			s.remoteUsed[idx] = remote;
			nesSaveSnapshot(s, f);
			sys.padData = nesCombinePad(s, local, remote);
			if(sendBatch)
			{
				uint32_t base = (f - 1) + D;
				std::memcpy(batch, &base, 4);
				batch[4] = s.localIn[(f - 1 + D) % NetSync::RING_SIZE];
				batch[5] = s.localIn[(f + D) % NetSync::RING_SIZE];
			}
		}
		else
		{
			local = sampled;
			s.localIn[idx] = local;
			// 5) 对端输入：真实已到直接用，否则预测（保持上一次收到的输入）
			remote = (s.remoteHave[idx] && s.remoteTag[idx] == f) ? s.remoteIn[idx] : s.lastRemoteInput;
			s.remoteUsed[idx] = remote;
			// 6) 保存当前帧开始前的快照（偶数帧才存）
			nesSaveSnapshot(s, f);
			// 7) 组合 padData 交给 fceu
			sys.padData = nesCombinePad(s, local, remote);
			// 8) 每 2 帧发送一次本地输入：奇数帧时打包 [f-1, f]
			if(sendBatch)
			{
				uint32_t base = f - 1;
				std::memcpy(batch, &base, 4);
				batch[4] = s.localIn[(f - 1) % NetSync::RING_SIZE];
				batch[5] = local;
			}
		}
		s.curFrame = f + 1;
		lk.unlock();
		if(hasChk)
			NetSync::sendPacket(NetSync::PKT_SYNC_CHK, chkPayload, 8);
		if(sendBatch)
			NetSync::sendPacket(NetSync::PKT_INPUT_BATCH, batch, sizeof batch);
		FCEUI_Emulate(taskCtx, holder, video, skip, audio);
		return;
	}
}

} // namespace

void NesSystem::runFrame(EmuSystemTaskContext taskCtx, EmuVideo *video, EmuAudio *audio)
{
	bool skip = !video && !optionCompatibleFrameskip;
	bool netActive = NetSync::shared.active.load(std::memory_order_relaxed);
	if(netActive || NesTas::isMovieActive() || NesTas::isPaused())
		skip = false; // 联机/TAS 播放录制时固定走完整渲染路径，避免 frameskip 改变时序导致回放不一致
	if(!netActive && NesTas::isPaused())
	{
		// TAS 暂停：游戏画面冻结，只有点击 +1f/+2f/+5f 才推进对应帧数（输入为点击瞬间的虚拟按键）
		uint32_t capturedPad = 0;
		if(!NesTas::consumeAdvanceFrame(capturedPad))
		{
			if(video)
				video->startUnchangedFrame(taskCtx);
			return;
		}
		auto holder = static_cast<NesSystemHolder&>(*this);
		padData = capturedPad;
		FCEUI_Emulate(taskCtx, holder, video, skip, audio);
		NesTas::syncMovieUi();
		return;
	}
	nesSyncRunFrame(taskCtx, *this, video, audio, skip);
}

void NesSystem::renderFramebuffer(EmuVideo &video)
{
	renderVideo({}, video, XBuf);
}

bool NesSystem::shouldFastForward() const
{
	if(NetSync::shared.active.load(std::memory_order_relaxed))
		return false; // 联机期间禁止 FDS 快进
	return fdsIsAccessing;
}

}

extern "C++" void FCEUD_SetPalette(uint8 index, uint8 r, uint8 g, uint8 b)
{
	using namespace EmuEx;
	if(index < 256)
	{
		fceuPaletteRGB[index][0] = r;
		fceuPaletteRGB[index][1] = g;
		fceuPaletteRGB[index][2] = b;
	}
	auto &sys = static_cast<NesSystem&>(gSystem());
	if(sys.pixFmt == PixelFmtRGB565)
	{
		sys.nativeCol.col16[index] = sys.pixFmt.desc().build(r >> 3, g >> 2, b >> 3, 0);
	}
	else // RGBA8888
	{
		auto desc = sys.pixFmt == PixelFmtBGRA8888 ? PixelDescBGRA8888Native : PixelDescRGBA8888Native;
		sys.nativeCol.col32[index] = desc.build(r, g, b, (uint8)0);
	}
	//log.debug("set palette {} {}", index, nativeCol[index]);
}

extern "C++" void FCEUPPU_FrameReady(EmuEx::EmuSystemTaskContext taskCtx, EmuEx::NesSystemHolder& sys, EmuEx::EmuVideo* video, uint8* buf)
{
	if(!video)
	{
		return;
	}
	if(!buf) [[unlikely]]
	{
		video->startUnchangedFrame(taskCtx);
		return;
	}
	sys.renderVideo(taskCtx, *video, buf);
}

extern "C++" void setDiskIsAccessing(bool on)
{
	using namespace EmuEx;
	auto &sys = static_cast<NesSystem&>(gSystem());
	if(sys.fastForwardDuringFdsAccess)
	{
		//if(on && !sys.fdsIsAccessing) log.debug("FDS access started");
		sys.fdsIsAccessing = on;
	}
	else
	{
		sys.fdsIsAccessing = false;
	}
}

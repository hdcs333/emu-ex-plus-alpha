/*  TAS 功能核心：基于 FCEUX movie.cpp 的 FM2 录制/回放、暂停/单帧推进、变速。 */

#include <cstring>
#include <cstdio>
#include <fstream>
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>
#include <fceu/driver.h>
#include <fceu/fceu.h>
#include <fceu/movie.h>
#include "NetSync.hh"
#include "Tas.hh"
import system;
import emuex;
import imagine;
import std;

namespace EmuEx::NesTas
{

namespace
{

std::atomic<bool> pausedFlag{false};
std::atomic<uint32_t> advanceRemaining{0};
std::atomic<uint32_t> advancePad{0};

void resetLuaForMovie()
{
	bool luaActive = false;
	std::vector<uint8_t> luaSrc;
	{
		std::lock_guard lk(NetSync::shared.mtx);
		luaActive = NetSync::shared.luaActive;
		luaSrc = NetSync::shared.luaSource;
	}
	// 每个录像从同一初始 Lua 状态开始，避免脚本内部状态累积导致回放不一致
	NetSync::loadLuaScript(luaActive, luaSrc);
}

std::string baseName(const std::string &p)
{
	auto slash = p.find_last_of('/');
	return slash == std::string::npos ? p : p.substr(slash + 1);
}

bool dirWritable(const std::string &dir)
{
	::mkdir(dir.c_str(), 0777);
	std::string testPath = dir + "/.write_test";
	std::ofstream t{testPath, std::ios::binary | std::ios::trunc};
	if(!t)
		return false;
	t.close();
	::unlink(testPath.c_str());
	return true;
}

std::string recordingDir()
{
	static std::string cached;
	if(!cached.empty())
		return cached;
	std::string external{"/sdcard/Download/NES.emu_TAS"};
	if(dirWritable(external))
	{
		cached = external;
		return cached;
	}
	std::string fallback{std::string{gApp().appContext().supportPath()} + "/TAS"};
	dirWritable(fallback);
	cached = fallback;
	return cached;
}

std::string recentListPath()
{
	return std::string{gApp().appContext().supportPath()} + "/nes-tas-recent.txt";
}

std::vector<std::string> readRecentPathsRaw()
{
	std::vector<std::string> out;
	std::ifstream f{recentListPath()};
	std::string line;
	while(std::getline(f, line))
	{
		if(!line.empty())
			out.push_back(line);
	}
	return out;
}

void saveRecentPaths(const std::vector<std::string> &paths)
{
	std::ofstream f{recentListPath(), std::ios::trunc};
	if(!f)
		return;
	for(auto &p : paths)
		f << p << '\n';
}

void addRecentMovie(const std::string &path)
{
	if(path.empty())
		return;
	auto paths = readRecentPathsRaw();
	std::erase(paths, path);
	paths.insert(paths.begin(), path);
	if(paths.size() > 20)
		paths.resize(20);
	saveRecentPaths(paths);
}

std::string makeRecordingPath()
{
	std::string dir = recordingDir();
	std::time_t t = std::time(nullptr);
	std::tm tm{};
	localtime_r(&t, &tm);
	char buf[64]{};
	std::strftime(buf, sizeof buf, "tas-%Y%m%d-%H%M%S.fm2", &tm);
	std::string base = dir + "/" + buf;
	std::string path = base;
	int i = 1;
	while(::access(path.c_str(), F_OK) == 0)
	{
		path = base.substr(0, base.size() - 4) + std::format("-{}", i++) + ".fm2";
	}
	return path;
}

}

bool isPaused() noexcept
{
	return pausedFlag.load();
}

bool isMovieActive()
{
	return FCEUMOV_Mode(MOVIEMODE_PLAY | MOVIEMODE_RECORD) != 0;
}

bool consumeAdvanceFrame(uint32_t &pad) noexcept
{
	for(;;)
	{
		uint32_t n = advanceRemaining.load();
		if(n == 0)
			return false;
		if(advanceRemaining.compare_exchange_weak(n, n - 1))
		{
			pad = advancePad.load();
			return true;
		}
	}
}

void requestAdvance(int frames)
{
	if(!pausedFlag.load() || frames <= 0)
		return;
	// 捕获点击按钮的瞬间虚拟按键状态（input.cc 已按 L+R 规则过滤到 padData）
	uint32_t pad = static_cast<NesSystem&>(gApp().system()).padData;
	advancePad.store(pad);
	advanceRemaining.fetch_add((uint32_t)frames);
}

void setPaused(bool on)
{
	pausedFlag.store(on);
	if(!on)
		advanceRemaining.store(0);
	gApp().tasAdvanceVisible.store(on);
}

void syncMovieUi()
{
	gApp().tasMoviePlayingLabel.store(FCEUMOV_Mode(MOVIEMODE_PLAY) != 0);
}

bool isRecording()
{
	return FCEUMOV_Mode(MOVIEMODE_RECORD);
}

bool isPlaying()
{
	return FCEUMOV_Mode(MOVIEMODE_PLAY);
}

double currentSpeed()
{
	return gApp().selectedRunSpeed;
}

void setSpeed(EmuApp &app, double speed)
{
	app.selectedRunSpeed = speed;
	app.setRunSpeed(speed);
}

bool startPlayback(EmuApp &app, const std::string &path, std::string &err)
{
	if(path.empty() || ::access(path.c_str(), R_OK) != 0)
	{
		err = "FM2 文件不存在或无法读取";
		return false;
	}
	bool ok = false;
	{
		auto suspendCtx = app.suspendEmulationThread();
		// FCEUI_LoadMovie 会停止当前 movie、重启游戏并从第 0 帧开始播放（内嵌 savestate 会自动载入）
		ok = FCEUI_LoadMovie(path.c_str(), true, 0);
		if(ok && !FCEUMOV_Mode(MOVIEMODE_PLAY))
			ok = false;
		if(ok)
			resetLuaForMovie();
	}
	{
		auto &appAudio = gApp().audio;
		FILE *f = ::fopen("/sdcard/Exagear/nes.emu/tas_debug.log", "a");
		if(f)
		{
			::fprintf(f, "startPlayback ok=%d sndRate=%u soundVol=%d audioEnabled=%d audioVol=%.2f audioRate=%d maxRate=%d\n",
				ok ? 1 : 0, (unsigned)FSettings.SndRate, FSettings.SoundVolume,
				(int)appAudio.isEnabled(), appAudio.volume(), appAudio.rate(), appAudio.maxRate());
			::fclose(f);
		}
	}
	if(!ok)
	{
		err = "无法加载录像文件";
		return false;
	}
	setPaused(false);
	syncMovieUi();
	addRecentMovie(path);
	return true;
}

bool startRecording(EmuApp &app, std::string &outPath, std::string &err)
{
	std::string path = makeRecordingPath();
	outPath = path;
	{
		auto suspendCtx = app.suspendEmulationThread();
		// 从 power-on 第 0 帧开始录制
		FCEUI_SaveMovie(path.c_str(), MOVIE_FLAG_FROM_POWERON, L"");
		if(FCEUMOV_Mode(MOVIEMODE_RECORD))
			resetLuaForMovie();
	}
	if(!FCEUMOV_Mode(MOVIEMODE_RECORD))
	{
		err = "无法开始录制（无法创建 FM2 文件）";
		return false;
	}
	setPaused(false);
	syncMovieUi();
	addRecentMovie(path);
	return true;
}

void stopRecording(EmuApp &app)
{
	std::string path;
	if(FCEUMOV_Mode(MOVIEMODE_RECORD))
	{
		path = FCEUI_GetMovieName();
		auto suspendCtx = app.suspendEmulationThread();
		FCEUI_StopMovie();
	}
	if(!path.empty())
		addRecentMovie(path);
	syncMovieUi();
}

void beforeLoadState()
{
	// 播放 FM2 时读档：按要求停止播放
	if(FCEUMOV_Mode(MOVIEMODE_PLAY | MOVIEMODE_FINISHED))
		FCEUI_StopMovie();
	syncMovieUi();
}

void onCloseSystem()
{
	std::string recPath;
	if(FCEUMOV_Mode(MOVIEMODE_RECORD))
	{
		recPath = FCEUI_GetMovieName();
		FCEUI_StopMovie();
	}
	else if(FCEUMOV_Mode(MOVIEMODE_PLAY | MOVIEMODE_FINISHED))
	{
		FCEUI_StopMovie();
	}
	if(!recPath.empty())
		addRecentMovie(recPath);
	pausedFlag.store(false);
	advanceRemaining.store(0);
	gApp().tasAdvanceVisible.store(false);
	gApp().tasMoviePlayingLabel.store(false);
	gApp().selectedRunSpeed = 1.;
}

void prepareForNetplay(EmuApp &app)
{
	std::string recPath;
	if(pausedFlag.load() || FCEUMOV_Mode(MOVIEMODE_PLAY | MOVIEMODE_RECORD | MOVIEMODE_FINISHED))
	{
		auto suspendCtx = app.suspendEmulationThread();
		if(FCEUMOV_Mode(MOVIEMODE_RECORD))
		{
			recPath = FCEUI_GetMovieName();
			FCEUI_StopMovie();
		}
		else if(FCEUMOV_Mode(MOVIEMODE_PLAY | MOVIEMODE_FINISHED))
		{
			FCEUI_StopMovie();
		}
	}
	if(!recPath.empty())
		addRecentMovie(recPath);
	setPaused(false);
	syncMovieUi();
	if(app.selectedRunSpeed != 1.)
	{
		app.selectedRunSpeed = 1.;
		app.setRunSpeed(1.);
	}
}

std::vector<RecentMovie> recentMovies()
{
	auto paths = readRecentPathsRaw();
	std::vector<RecentMovie> out;
	std::vector<std::string> kept;
	for(auto &p : paths)
	{
		std::ifstream f{p};
		if(!f.good())
			continue;
		kept.push_back(p);
		out.push_back({p, baseName(p)});
		if(out.size() >= 20)
			break;
	}
	if(kept.size() != paths.size())
		saveRecentPaths(kept);
	return out;
}

void initTas(EmuApp &app)
{
	app.onTasAdvanceFrame = [](int frames)
	{
		requestAdvance(frames);
	};
}

}

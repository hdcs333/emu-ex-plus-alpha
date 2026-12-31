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
std::vector<uint8_t> movieP1Bits; // 当前播放 FM2 的 1P 每帧输入（bit7=A..bit0=R）

void clearInputTable()
{
	movieP1Bits.clear();
	auto &app = gApp();
	app.tasInputTableVisible.store(false);
	app.tasInputFrameCount = 0;
	app.tasInputRowStart = 0;
	app.tasInputCurrentFrame = -1;
	app.tasInputButtons.fill(0);
}

void parseMovieInputs(const std::string &path)
{
	movieP1Bits.clear();
	std::ifstream f{path};
	if(!f)
		return;
	std::string line;
	while(std::getline(f, line))
	{
		if(!line.empty() && line.back() == '\r')
			line.pop_back();
		if(line.empty() || line[0] != '|')
			continue;
		auto p1 = line.find('|', 1);
		if(p1 == std::string::npos)
			continue;
		auto p2 = line.find('|', p1 + 1);
		if(p2 == std::string::npos)
			continue;
		auto field = line.substr(p1 + 1, p2 - p1 - 1);
		uint8_t bits = 0;
		for(int i = 0; i < 8; i++)
		{
			bits <<= 1;
			char c = i < (int)field.size() ? field[i] : '.';
			if(c != '.' && c != ' ')
				bits |= 1;
		}
		movieP1Bits.push_back(bits);
		if(movieP1Bits.size() >= 2'000'000)
			break;
	}
}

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
	auto &app = gApp();
	bool playing = FCEUMOV_Mode(MOVIEMODE_PLAY) != 0;
	app.tasMoviePlayingLabel.store(playing);
	bool tableOk = playing && !movieP1Bits.empty();
	app.tasInputTableVisible.store(tableOk);
	if(tableOk)
	{
		int count = (int)movieP1Bits.size();
		int cur = FCEUMOV_GetFrame() - 1;
		if(cur < 0)
			cur = 0;
		if(cur >= count)
			cur = count - 1;
		int rows = EmuApp::tasInputTableRows;
		int start = std::max(0, cur - (rows - 1));
		app.tasInputRowStart = start;
		app.tasInputCurrentFrame = cur;
		app.tasInputFrameCount = count;
		for(int i = 0; i < rows; i++)
		{
			int fr = start + i;
			app.tasInputButtons[i] = fr < count ? movieP1Bits[fr] : 0;
		}
	}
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

bool startPlayback(EmuApp &app, const std::string &path, bool readOnly, std::string &err)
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
		ok = FCEUI_LoadMovie(path.c_str(), readOnly, 0);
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
			::fprintf(f, "startPlayback ok=%d ro=%d sndRate=%u soundVol=%d audioEnabled=%d audioVol=%.2f audioRate=%d maxRate=%d\n",
				ok ? 1 : 0, readOnly ? 1 : 0, (unsigned)FSettings.SndRate, FSettings.SoundVolume,
				(int)appAudio.isEnabled(), appAudio.volume(), appAudio.rate(), appAudio.maxRate());
			::fclose(f);
		}
	}
	if(!ok)
	{
		err = "无法加载录像文件";
		return false;
	}
	if(ok)
		parseMovieInputs(path);
	else
		clearInputTable();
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
	clearInputTable();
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
	// 只读播放时读档：按要求停止播放
	// 可读写播放时读档不停止，由 FCEUX 的 read+write 读档逻辑转为从该状态继续录制（保留前面帧）
	if(FCEUMOV_Mode(MOVIEMODE_PLAY | MOVIEMODE_FINISHED) && FCEUI_GetMovieToggleReadOnly())
		FCEUI_StopMovie();
	syncMovieUi();
}

void afterLoadState()
{
	// 可读写播放中读档：若该存档不带 movie 信息，则把当前播放转为从此处继续录制
	if(!FCEUI_GetMovieToggleReadOnly() && FCEUMOV_Mode(MOVIEMODE_PLAY))
		FCEUI_MovieToggleRecording();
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
	clearInputTable();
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
	clearInputTable();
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

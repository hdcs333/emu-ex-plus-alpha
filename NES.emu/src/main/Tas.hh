#pragma once

/*  TAS（FM2 录制/回放、帧暂停、变速）普通符号接口。
    被 Main.cc（system 模块实现单元，全局模块片段 include）与普通 TU 共同包含。 */

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace EmuEx
{

class EmuApp;

namespace NesTas
{

struct RecentMovie
{
	std::string path;
	std::string name;
};

bool isPaused() noexcept; // TAS 暂停中（与普通菜单暂停不同）
bool isMovieActive(); // 正在播放/录制 FM2（需关闭跳帧保证确定性）
bool consumeAdvanceFrame(uint32_t &pad) noexcept; // 取走一帧步进请求及点击时捕获的输入
void requestAdvance(int frames = 1);
void setPaused(bool on);
bool isRecording();
bool isPlaying();
double currentSpeed();
void setSpeed(EmuApp &app, double speed);
bool startPlayback(EmuApp &app, const std::string &path, bool readOnly, std::string &err);
bool startRecording(EmuApp &app, std::string &outPath, std::string &err);
void stopRecording(EmuApp &app);
void syncMovieUi(); // 根据当前 movie 状态刷新播放标签与输入表
void beforeLoadState(); // 只读播放时读档前停止播放
void afterLoadState(); // 读档完成后刷新 movie 状态 UI
void onCloseSystem(); // 关闭/切换游戏时停止录制/播放并重置状态
void prepareForNetplay(EmuApp &app); // 联机前停止 TAS 并恢复 1x 速度
std::vector<RecentMovie> recentMovies();
void initTas(EmuApp &app);

}
}

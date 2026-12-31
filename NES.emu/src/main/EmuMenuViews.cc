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

#include <emuframework/viewUtils.hh>
#include <emuframework/FilePicker.hh>
#include "LanChat.hh"
#include "Tas.hh"
#include <fceu/driver.h>
#include <fceu/types.h>
#include <fceu/fceulua.h>
#include <fceu/fds.h>
#include <fceu/sound.h>
#include <fceu/fceu.h>
#include <fceu/cheat.h>
#undef PS
#include <fceu/utils/crc32.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <poll.h>
#include <fcntl.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <deque>
#include <vector>
#include <array>
#include <algorithm>
#include <fstream>
#include <cstring>
#include <chrono>
#include "NetSync.hh"
import system;
import emuex;
import imagine;
import std;

namespace EmuEx
{

using namespace IG;
using MainAppHelper = EmuAppHelperBase<MainApp>;

class ConsoleOptionView : public TableView, public MainAppHelper
{
	BoolMenuItem fourScore
	{
		"4 人适配器", attachParams(),
		(bool)system().optionFourScore,
		[this](BoolMenuItem &item, View &, Input::Event e)
		{
			system().sessionOptionSet();
			system().optionFourScore = item.flipBoolValue(*this);
			system().setupNESFourScore();
		}
	};

	static uint16_t packInputEnums(ESI port1, ESI port2)
	{
		return (uint16_t)port1 | ((uint16_t)port2 << 8);
	}

	static std::pair<ESI, ESI> unpackInputEnums(uint16_t packed)
	{
		return {ESI(packed & 0xFF), ESI(packed >> 8)};
	}

	TextMenuItem inputPortsItem[4]
	{
		{"自动",          attachParams(), {.id = packInputEnums(SI_UNSET, SI_UNSET)}},
		{"手柄",      attachParams(), {.id = packInputEnums(SI_GAMEPAD, SI_GAMEPAD)}},
		{"光枪（2P，NES）", attachParams(), {.id = packInputEnums(SI_GAMEPAD, SI_ZAPPER)}},
		{"光枪（1P，VS）",  attachParams(), {.id = packInputEnums(SI_ZAPPER, SI_GAMEPAD)}},
	};

	MultiChoiceMenuItem inputPorts
	{
		"输入端口", attachParams(),
		MenuId{packInputEnums(system().inputPort1.value(), system().inputPort2.value())},
		inputPortsItem,
		{
			.defaultItemOnSelect = [this](TextMenuItem &item)
			{
				system().sessionOptionSet();
				auto [port1, port2] = unpackInputEnums(item.id);
				system().inputPort1 = port1;
				system().inputPort2 = port2;
				system().setupNESInputPorts();
			}
		}
	};

	BoolMenuItem fcMic
	{
		"P2 Start 作为麦克风", attachParams(),
		replaceP2StartWithMicrophone,
		[this](BoolMenuItem &item, View &, Input::Event e)
		{
			system().sessionOptionSet();
			replaceP2StartWithMicrophone = item.flipBoolValue(*this);
		}
	};

	TextMenuItem videoSystemItem[4]
	{
		{"自动",  attachParams(), {.id = 0}},
		{"NTSC",  attachParams(), {.id = 1}},
		{"PAL",   attachParams(), {.id = 2}},
		{"Dendy", attachParams(), {.id = 3}},
	};

	MultiChoiceMenuItem videoSystem
	{
		"制式", attachParams(),
		MenuId{system().optionVideoSystem},
		videoSystemItem,
		{
			.onSetDisplayString = [](auto idx, Gfx::Text &t)
			{
				if(idx == 0)
				{
					t.resetString(dendy ? "Dendy" : pal_emulation ? "PAL" : "NTSC");
					return true;
				}
				return false;
			},
			.defaultItemOnSelect = [this](TextMenuItem &item, Input::Event e)
			{
				system().sessionOptionSet();
				system().optionVideoSystem = item.id;
				setRegion(item.id, system().optionDefaultVideoSystem, system().autoDetectedRegion);
				app().promptSystemReloadDueToSetOption(attachParams(), e);
			}
		},
	};

	BoolMenuItem compatibleFrameskip
	{
		"跳帧模式", attachParams(),
		(bool)system().optionCompatibleFrameskip,
		"快速", "兼容",
		[this](BoolMenuItem &item, View &, Input::Event e)
		{
			if(!item.boolValue())
			{
				app().pushAndShowModalView(makeView<YesNoAlertView>(
					"如果当前游戏在快进/跳帧时出现花屏，请使用兼容模式（"
					"会增加 CPU 占用）。",
					YesNoAlertView::Delegates
					{
						.onYes = [this, &item]
						{
							system().sessionOptionSet();
							system().optionCompatibleFrameskip = item.flipBoolValue(*this);
						}
					}), e);
			}
			else
			{
				system().sessionOptionSet();
				system().optionCompatibleFrameskip = item.flipBoolValue(*this);
			}
		}
	};

	TextHeadingMenuItem videoHeading{"视频", attachParams()};

	static uint16_t packVideoLines(uint8_t start, uint8_t total)
	{
		return (uint16_t)start | ((uint16_t)total << 8);
	}

	static std::pair<uint8_t, uint8_t> unpackVideoLines(uint16_t packed)
	{
		return {uint8_t(packed & 0xFF), uint8_t(packed >> 8)};
	}

	TextMenuItem visibleVideoLinesItem[4]
	{
		{"8+224", attachParams(), {.id = packVideoLines(8, 224)}},
		{"8+232", attachParams(), {.id = packVideoLines(8, 232)}},
		{"0+232", attachParams(), {.id = packVideoLines(0, 232)}},
		{"0+240", attachParams(), {.id = packVideoLines(0, 240)}},
	};

	MultiChoiceMenuItem visibleVideoLines
	{
		"可见行数", attachParams(),
		MenuId{packVideoLines(system().optionStartVideoLine, system().optionVisibleVideoLines)},
		visibleVideoLinesItem,
		{
			.defaultItemOnSelect = [this](TextMenuItem &item)
			{
				auto [startLine, lines] = unpackVideoLines(item.id);
				system().sessionOptionSet();
				system().optionStartVideoLine = startLine;
				system().optionVisibleVideoLines = lines;
				system().updateVideoPixmap(app().video, system().optionHorizontalVideoCrop, system().optionVisibleVideoLines);
				system().renderFramebuffer(app().video);
				app().viewController().placeEmuViews();
			}
		}
	};

	BoolMenuItem horizontalVideoCrop
	{
		"两侧裁掉 8 像素", attachParams(),
		(bool)system().optionHorizontalVideoCrop,
		[this](BoolMenuItem &item)
		{
			system().sessionOptionSet();
			system().optionHorizontalVideoCrop = item.flipBoolValue(*this);
			system().updateVideoPixmap(app().video, system().optionHorizontalVideoCrop, system().optionVisibleVideoLines);
			system().renderFramebuffer(app().video);
			app().viewController().placeEmuViews();
		}
	};

	TextHeadingMenuItem overclocking{"超频", attachParams()};

	BoolMenuItem overclockingEnabled
	{
		"启用", attachParams(),
		overclock_enabled,
		[this](BoolMenuItem &item)
		{
			system().sessionOptionSet();
			overclock_enabled = item.flipBoolValue(*this);
		}
	};

	DualTextMenuItem extraLines
	{
		"每帧额外行数", std::to_string(postrenderscanlines), attachParams(),
		[this](const Input::Event &e)
		{
			pushAndShowNewCollectValueRangeInputView<int, 0, maxExtraLinesPerFrame>(attachParams(), e,
				"输入 0 到 30000", std::to_string(postrenderscanlines),
				[this](CollectTextInputView&, auto val)
				{
					system().sessionOptionSet();
					postrenderscanlines = val;
					extraLines.set2ndName(std::to_string(val));
					return true;
				});
		}
	};

	DualTextMenuItem vblankMultipler
	{
		"垂直消隐行倍数", std::to_string(vblankscanlines), attachParams(),
		[this](const Input::Event &e)
		{
			pushAndShowNewCollectValueRangeInputView<int, 0, maxVBlankMultiplier>(attachParams(), e,
				"输入 0 到 16", std::to_string(vblankscanlines),
				[this](CollectTextInputView&, auto val)
				{
					system().sessionOptionSet();
					vblankscanlines = val;
					vblankMultipler.set2ndName(std::to_string(val));
					return true;
				});
		}
	};

	std::array<MenuItem*, 12> menuItem
	{
		&inputPorts,
		&fourScore,
		&fcMic,
		&compatibleFrameskip,
		&videoHeading,
		&videoSystem,
		&visibleVideoLines,
		&horizontalVideoCrop,
		&overclocking,
		&overclockingEnabled,
		&extraLines,
		&vblankMultipler,
	};

public:
	ConsoleOptionView(ViewAttachParams attach):
		TableView
		{
			"主机选项",
			attach,
			menuItem
		} {}

	void onShow() override
	{
		TableView::onShow();
		bool lock = NetSync::shared.netplayMode.load() || NetSync::shared.active.load();
		// 联机期间锁定影响模拟一致性的选项（输入端口/4人适配器/麦克风/PAL-NTSC/超频/跳帧）
		inputPorts.setActive(!lock);
		fourScore.setActive(!lock);
		fcMic.setActive(!lock);
		compatibleFrameskip.setActive(!lock);
		videoSystem.setActive(!lock);
		overclockingEnabled.setActive(!lock);
		extraLines.setActive(!lock);
		vblankMultipler.setActive(!lock);
	}
};

class CustomVideoOptionView : public VideoOptionView, public MainAppHelper
{
	using MainAppHelper::app;
	using MainAppHelper::system;

	BoolMenuItem spriteLimit
	{
		"精灵数量限制", attachParams(),
		(bool)system().optionSpriteLimit,
		[this](BoolMenuItem &item, View &, Input::Event e)
		{
			system().optionSpriteLimit = item.flipBoolValue(*this);
			FCEUI_DisableSpriteLimitation(!system().optionSpriteLimit);
		}
	};

	TextMenuItem videoSystemItem[4]
	{
		{"自动", attachParams(), [this](){ system().optionDefaultVideoSystem = 0; }},
		{"NTSC", attachParams(), [this](){ system().optionDefaultVideoSystem = 1; }},
		{"PAL", attachParams(), [this](){ system().optionDefaultVideoSystem = 2; }},
		{"Dendy", attachParams(), [this](){ system().optionDefaultVideoSystem = 3; }},
	};

	MultiChoiceMenuItem videoSystem
	{
		"默认视频制式", attachParams(),
		system().optionDefaultVideoSystem.value(),
		videoSystemItem
	};

	static constexpr auto digitalPrimePalPath = "Digital Prime (FBX).pal";
	static constexpr auto smoothPalPath = "Smooth V2 (FBX).pal";
	static constexpr auto magnumPalPath = "Magnum (FBX).pal";
	static constexpr auto classicPalPath = "Classic (FBX).pal";
	static constexpr auto wavebeamPalPath = "Wavebeam.pal";
	static constexpr auto lightfulPalPath = "Lightful.pal";
	static constexpr auto palightfulPalPath = "Palightful.pal";
	static constexpr auto fiveRealityPalPath = "Five Reality.pal";

	void setPalette(ApplicationContext ctx, CStringView palPath)
	{
		if(palPath.size())
			system().defaultPalettePath = palPath;
		else
			system().defaultPalettePath = {};
		system().setDefaultPalette(ctx, palPath);
		auto &app = EmuApp::get(ctx);
		app.renderSystemFramebuffer();
	}

	constexpr size_t defaultPaletteCustomFileIdx()
	{
		return lastIndex(defaultPalItem);
	}

	TextMenuItem defaultPalItem[8]
	{
		{"FCEUX",               attachParams(), [this]() { setPalette(appContext(), ""); }},
		{"Digital Prime (FBX)", attachParams(), [this]() { setPalette(appContext(), digitalPrimePalPath); }},
		{"Smooth V2 (FBX)",     attachParams(), [this]() { setPalette(appContext(), smoothPalPath); }},
		{"Magnum (FBX)",        attachParams(), [this]() { setPalette(appContext(), magnumPalPath); }},
		{"Classic (FBX)",       attachParams(), [this]() { setPalette(appContext(), classicPalPath); }},
		{"Wavebeam",            attachParams(), [this]() { setPalette(appContext(), wavebeamPalPath); }},
		{"Five Reality",        attachParams(), [this]() { setPalette(appContext(), fiveRealityPalPath); }},
		{"自定义文件", attachParams(), [this](Input::Event e)
			{
				auto fsFilter = [](std::string_view name) { return endsWithAnyCaseless(name, ".pal"); };
				auto fPicker = makeView<FilePicker>(FSPicker::Mode::FILE, fsFilter, e, false);
				fPicker->setOnSelectPath(
					[this](FSPicker &picker, CStringView path, std::string_view name, Input::Event)
					{
						setPalette(appContext(), path.data());
						defaultPal.setSelected(defaultPaletteCustomFileIdx());
						dismissPrevious();
						picker.dismiss();
					});
				fPicker->setPath(app().contentSearchPath, e);
				app().pushAndShowModalView(std::move(fPicker), e);
				return false;
			}},
	};

	MultiChoiceMenuItem defaultPal
	{
		"默认调色板", attachParams(),
		[this]()
		{
			if(system().defaultPalettePath.empty()) return 0;
			if(system().defaultPalettePath == digitalPrimePalPath) return 1;
			if(system().defaultPalettePath == smoothPalPath) return 2;
			if(system().defaultPalettePath == magnumPalPath) return 3;
			if(system().defaultPalettePath == classicPalPath) return 4;
			if(system().defaultPalettePath == wavebeamPalPath) return 5;
			if(system().defaultPalettePath == fiveRealityPalPath) return 6;
			return (int)defaultPaletteCustomFileIdx();
		}(),
		defaultPalItem,
		{
			.onSetDisplayString = [this](auto idx, Gfx::Text &t)
			{
				if(idx == defaultPaletteCustomFileIdx())
				{
					t.resetString(withoutDotExtension(appContext().fileUriDisplayName(system().defaultPalettePath)));
					return true;
				}
				return false;
			}
		},
	};

	TextMenuItem visibleVideoLinesItem[4]
	{
		{"8+224", attachParams(), setVisibleVideoLinesDel(8, 224)},
		{"8+232", attachParams(), setVisibleVideoLinesDel(8, 232)},
		{"0+232", attachParams(), setVisibleVideoLinesDel(0, 232)},
		{"0+240", attachParams(), setVisibleVideoLinesDel(0, 240)},
	};

	MultiChoiceMenuItem visibleVideoLines
	{
		"默认可见行数", attachParams(),
		[this]()
		{
			switch(system().optionDefaultVisibleVideoLines)
			{
				default: return 0;
				case 232: return system().optionDefaultStartVideoLine == 8 ? 1 : 2;
				case 240: return 3;
			}
		}(),
		visibleVideoLinesItem
	};

	TextMenuItem::SelectDelegate setVisibleVideoLinesDel(uint8_t startLine, uint8_t lines)
	{
		return [this, startLine, lines]()
		{
			system().optionDefaultStartVideoLine = startLine;
			system().optionDefaultVisibleVideoLines = lines;
		};
	}

	BoolMenuItem correctLineAspect
	{
		"校正扫描线宽高比", attachParams(),
		(bool)system().optionCorrectLineAspect,
		[this](BoolMenuItem &item)
		{
			system().optionCorrectLineAspect = item.flipBoolValue(*this);
			app().viewController().placeEmuViews();
		}
	};

public:
	CustomVideoOptionView(ViewAttachParams attach, EmuVideoLayer &layer): VideoOptionView{attach, layer, true}
	{
		loadStockItems();
		item.emplace_back(&systemSpecificHeading);
		item.emplace_back(&defaultPal);
		item.emplace_back(&videoSystem);
		item.emplace_back(&spriteLimit);
		item.emplace_back(&visibleVideoLines);
		item.emplace_back(&correctLineAspect);
	}
};

class CustomAudioOptionView : public AudioOptionView, public MainAppHelper
{
	using MainAppHelper::system;

	void setQuality(int quaility)
	{
		system().optionSoundQuality = quaility;
		FCEUI_SetSoundQuality(quaility);
	}

	TextMenuItem qualityItem[3]
	{
		{"普通", attachParams(), [this](){ setQuality(0); }},
		{"高", attachParams(), [this]() { setQuality(1); }},
		{"最高", attachParams(), [this]() { setQuality(2); }}
	};

	MultiChoiceMenuItem quality
	{
		"模拟质量", attachParams(),
		system().optionSoundQuality.value(),
		qualityItem
	};

	BoolMenuItem lowPassFilter
	{
		"低通滤波", attachParams(),
		(bool)FSettings.lowpass,
		[this](BoolMenuItem &item)
		{
			FCEUI_SetLowPass(item.flipBoolValue(*this));
		}
	};

	BoolMenuItem swapDutyCycles
	{
		"交换占空比", attachParams(),
		swapDuty,
		[this](BoolMenuItem &item)
		{
			swapDuty = item.flipBoolValue(*this);
		}
	};

	TextHeadingMenuItem mixer{"混音器", attachParams()};

	BoolMenuItem squareWave1
	{
		"方波 1", attachParams(),
		(bool)FSettings.Square1Volume,
		[this](BoolMenuItem &item)
		{
			FSettings.Square1Volume = item.flipBoolValue(*this) ? 256 : 0;
		}
	};

	BoolMenuItem squareWave2
	{
		"方波 2", attachParams(),
		(bool)FSettings.Square2Volume,
		[this](BoolMenuItem &item)
		{
			FSettings.Square2Volume = item.flipBoolValue(*this) ? 256 : 0;
		}
	};

	BoolMenuItem triangleWave1
	{
		"三角波", attachParams(),
		(bool)FSettings.TriangleVolume,
		[this](BoolMenuItem &item)
		{
			FSettings.TriangleVolume = item.flipBoolValue(*this) ? 256 : 0;
		}
	};

	BoolMenuItem noise
	{
		"噪声", attachParams(),
		(bool)FSettings.NoiseVolume,
		[this](BoolMenuItem &item)
		{
			FSettings.NoiseVolume = item.flipBoolValue(*this) ? 256 : 0;
		}
	};

	BoolMenuItem dpcm
	{
		"DPCM", attachParams(),
		(bool)FSettings.PCMVolume,
		[this](BoolMenuItem &item)
		{
			FSettings.PCMVolume = item.flipBoolValue(*this) ? 256 : 0;
		}
	};

public:
	CustomAudioOptionView(ViewAttachParams attach, EmuAudio& audio): AudioOptionView{attach, audio, true}
	{
		loadStockItems();
		item.emplace_back(&quality);
		item.emplace_back(&lowPassFilter);
		item.emplace_back(&swapDutyCycles);
		item.emplace_back(&mixer);
		item.emplace_back(&squareWave1);
		item.emplace_back(&squareWave2);
		item.emplace_back(&triangleWave1);
		item.emplace_back(&noise);
		item.emplace_back(&dpcm);
	}
};

class CustomFilePathOptionView : public FilePathOptionView, public MainAppHelper
{
	using MainAppHelper::app;
	using MainAppHelper::system;

	TextMenuItem cheatsPath
	{
		cheatsMenuName(appContext(), system().cheatsDir), attachParams(),
		[this](const Input::Event &e)
		{
			pushAndShow(makeViewWithName<UserPathSelectView>("作弊码", system().userPath(system().cheatsDir),
				[this](CStringView path)
				{
					NesSystem::log.info("set cheats path:{}", path);
					system().cheatsDir = path;
					cheatsPath.compile(cheatsMenuName(appContext(), path));
				}), e);
		}
	};

	TextMenuItem patchesPath
	{
		patchesMenuName(appContext(), system().patchesDir), attachParams(),
		[this](const Input::Event &e)
		{
			pushAndShow(makeViewWithName<UserPathSelectView>("补丁", system().userPath(system().patchesDir),
				[this](CStringView path)
				{
					NesSystem::log.info("set patches path:{}", path);
					system().patchesDir = path;
					patchesPath.compile(patchesMenuName(appContext(), path));
				}), e);
		}
	};

	TextMenuItem palettesPath
	{
		palettesMenuName(appContext(), system().palettesDir), attachParams(),
		[this](const Input::Event &e)
		{
			pushAndShow(makeViewWithName<UserPathSelectView>("调色板", system().userPath(system().palettesDir),
				[this](CStringView path)
				{
					NesSystem::log.info("set palettes path:{}", path);
					system().palettesDir = path;
					palettesPath.compile(palettesMenuName(appContext(), path));
				}), e);
		}
	};

	TextMenuItem fdsBios
	{
		biosMenuEntryStr(system().fdsBiosPath), attachParams(),
		[this](TextMenuItem &, View &, Input::Event e)
		{
			pushAndShow(makeViewWithName<DataFileSelectView<>>("磁盘系统 BIOS",
				app().validSearchPath(FS::dirnameUri(system().fdsBiosPath)),
				[this](CStringView path, FS::file_type type)
				{
					system().fdsBiosPath = path;
					NesSystem::log.info("set fds bios:{}", path);
					fdsBios.compile(biosMenuEntryStr(path));
					return true;
				}, hasFDSBIOSExtension), e);
		}
	};

	std::string biosMenuEntryStr(CStringView path) const
	{
		return std::format("磁盘系统 BIOS：{}", appContext().fileUriDisplayName(path));
	}

public:
	CustomFilePathOptionView(ViewAttachParams attach): FilePathOptionView{attach, true}
	{
		loadStockItems();
		item.emplace_back(&cheatsPath);
		item.emplace_back(&patchesPath);
		item.emplace_back(&palettesPath);
		item.emplace_back(&fdsBios);
	}
};

class FDSControlView : public TableView, public MainAppHelper
{
private:
	static constexpr unsigned DISK_SIDES = 4;
	TextMenuItem setSide[DISK_SIDES]
	{
		{
			"设置磁盘 1 A 面", attachParams(),
			[this](View &view, Input::Event e)
			{
				FCEU_FDSSetDisk(0, static_cast<NesSystemHolder&>(system()));
				view.dismiss();
			}
		},
		{
			"设置磁盘 1 B 面", attachParams(),
			[this](View &view, Input::Event e)
			{
				FCEU_FDSSetDisk(1, static_cast<NesSystemHolder&>(system()));
				view.dismiss();
			}
		},
		{
			"设置磁盘 2 A 面", attachParams(),
			[this](View &view, Input::Event e)
			{
				FCEU_FDSSetDisk(2, static_cast<NesSystemHolder&>(system()));
				view.dismiss();
			}
		},
		{
			"设置磁盘 2 B 面", attachParams(),
			[this](View &view, Input::Event e)
			{
				FCEU_FDSSetDisk(3, static_cast<NesSystemHolder&>(system()));
				view.dismiss();
			}
		}
	};

	TextMenuItem insertEject
	{
		"弹出", attachParams(),
		[](View& view)
		{
			if(FCEU_FDSInserted())
			{
				FCEU_FDSInsert();
				view.dismiss();
			}
		}
	};

	std::array<TextMenuItem*, 5> items{&setSide[0], &setSide[1], &setSide[2], &setSide[3], &insertEject};

public:
	FDSControlView(ViewAttachParams attach):
		TableView
		{
			"FDS 控制",
			attach,
			items
		}
	{
		setSide[0].setActive(0 < FCEU_FDSSides());
		setSide[1].setActive(1 < FCEU_FDSSides());
		setSide[2].setActive(2 < FCEU_FDSSides());
		setSide[3].setActive(3 < FCEU_FDSSides());
		insertEject.setActive(FCEU_FDSInserted());
	}
};

// ==================== 局域网联机 / 聊天 ====================
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace
{

static bool writeAll(int fd, const void *data, size_t size, int timeoutMs = 5000)
{
	auto *ptr = reinterpret_cast<const uint8_t*>(data);
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};
	while(size)
	{
		auto n = ::send(fd, ptr, size, MSG_NOSIGNAL);
		if(n > 0)
		{
			ptr += n;
			size -= (size_t)n;
			continue;
		}
		if(n < 0 && errno == EINTR)
			continue;
		if(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		{
			// 非阻塞 socket（客户端）/高延迟网络遇到发送缓冲满：等可写后重试
			auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
			if(remainMs <= 0)
				return false;
			pollfd pfd{fd, POLLOUT, 0};
			int rc;
			do
			{
				rc = ::poll(&pfd, 1, (int)remainMs);
			} while(rc < 0 && errno == EINTR);
			if(rc <= 0)
				return false;
			continue;
		}
		return false;
	}
	return true;
}

static bool readAll(int fd, void *data, size_t size, int timeoutMs)
{
	auto *ptr = reinterpret_cast<uint8_t*>(data);
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};
	while(size)
	{
		auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
		if(remainMs <= 0)
			return false;
		pollfd pfd{fd, POLLIN, 0};
		int rc;
		do
		{
			rc = ::poll(&pfd, 1, (int)remainMs);
		} while(rc < 0 && errno == EINTR);
		if(rc <= 0)
			return false;
		auto n = ::recv(fd, ptr, size, 0);
		if(n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
			continue;
		if(n <= 0)
			return false;
		ptr += n;
		size -= (size_t)n;
	}
	return true;
}

struct HelloPacket
{
	uint32_t magic{0x4D45534E}; // "NSEM"
	uint32_t crc{};
	uint64_t size{};
};

static constexpr size_t helloReplySize = 160;

// 固定 64 字节、以 0 填充的握手回复：客户端按固定长度读，避免中文 UTF-8 被截断
static void sendHelloReply(int fd, std::string_view msg)
{
	char buf[helloReplySize]{};
	if(msg.size() > helloReplySize - 1)
		msg = msg.substr(0, helloReplySize - 1);
	std::memcpy(buf, msg.data(), msg.size());
	writeAll(fd, buf, helloReplySize);
}

// 加入房间时房主向客机传输 ROM 文件的头部（固定 160 字节，与 helloReplySize 相同）
struct RomTransferHeader
{
	char magic[8]; // "NESROM01"
	uint32_t crc;
	uint32_t size;
	uint16_t nameLen;
	uint16_t reserved;
	char name[140];
};
static_assert(sizeof(RomTransferHeader) == helloReplySize);

struct LanRoom
{
	std::atomic<bool> hosting{};
	std::thread worker;
	int listenFd{-1};
	std::atomic<int> connFd{-1};
	std::atomic<int> latencyMs{-1};
	std::atomic<uint32_t> gen{0}; // 会话代号：旧连接/旧线程的延迟回调不干扰新会话
	std::atomic<bool> joiningRoom{false}; // 正在加入房间（下载/加载 ROM），加载时不要关闭连接
	std::string pendingRomPath;
	std::string pendingRomName;
	std::atomic<bool> romLoadDone{false};
	std::atomic<uint32_t> romLoadGen{0};
	uint16_t port{};
	std::mutex mtx;
	std::string status;
	std::string clientStatus;
	std::deque<std::string> chatIn;
	std::vector<std::string> history;
	std::mutex sendMtx;

	void setStatus(std::string str)
	{
		std::scoped_lock lock{mtx};
		status = std::move(str);
	}

	std::string getStatus()
	{
		std::scoped_lock lock{mtx};
		return status;
	}

	void setClientStatus(std::string str)
	{
		std::scoped_lock lock{mtx};
		clientStatus = std::move(str);
	}

	std::string getClientStatus()
	{
		std::scoped_lock lock{mtx};
		return clientStatus;
	}

	void pushChat(std::string str)
	{
		std::scoped_lock lock{mtx};
		chatIn.emplace_back(std::move(str));
		history.emplace_back(str);
		if(history.size() > 200)
			history.erase(history.begin());
	}

	bool popChat(std::string &out)
	{
		std::scoped_lock lock{mtx};
		if(chatIn.empty())
			return false;
		out = std::move(chatIn.front());
		chatIn.pop_front();
		return true;
	}
};

static LanRoom &lanRoom()
{
	static LanRoom room;
	return room;
}

// 对某个目的地建 UDP socket（不会真发包），用 getsockname 取该路由出口网卡的本地 IP。
// 比起 getifaddrs 的好处：不依赖 API 24+ 的符号（我们按 API 21 链接）。
static std::string outboundIpFor(const char *dest)
{
	int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
	if(fd < 0)
		return {};
	sockaddr_in target{};
	target.sin_family = AF_INET;
	target.sin_port = htons(53);
	if(inet_pton(AF_INET, dest, &target.sin_addr) != 1)
	{
		::close(fd);
		return {};
	}
	if(::connect(fd, reinterpret_cast<sockaddr*>(&target), sizeof target) < 0)
	{
		::close(fd);
		return {};
	}
	sockaddr_in local{};
	socklen_t len = sizeof local;
	int rc = getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len);
	::close(fd);
	if(rc < 0)
		return {};
	char buf[INET_ADDRSTRLEN]{};
	if(!inet_ntop(AF_INET, &local.sin_addr, buf, sizeof buf))
		return {};
	std::string ip{buf};
	if(ip.starts_with("127.") || ip == "0.0.0.0")
		return {};
	return ip;
}

// 本机 IPv4：先 Tailscale(100.x)，再 Wi-Fi/局域网
static std::vector<std::string> localIPv4List()
{
	std::vector<std::string> list;
	// 100.100.100.100 是 Tailscale MagicDNS，只有开了 Tailscale 才可路由
	for(const char *dest : {"100.100.100.100", "8.8.8.8", "192.168.1.1"})
	{
		auto ip = outboundIpFor(dest);
		if(!ip.empty())
			list.push_back(ip);
	}
	std::sort(list.begin(), list.end());
	list.erase(std::unique(list.begin(), list.end()), list.end());
	auto rank = [](const std::string &s) -> int
	{
		if(s.starts_with("100."))
			return 0;
		if(s.starts_with("192.168.") || s.starts_with("10."))
			return 1;
		return 2;
	};
	std::sort(list.begin(), list.end(), [&](const std::string &a, const std::string &b)
	{
		return rank(a) < rank(b);
	});
	return list;
}

// "ip:port / ip:port" 形式的房间地址
static std::string roomAddressStr(uint16_t port)
{
	auto ips = localIPv4List();
	std::string str;
	for(auto &ip : ips)
	{
		if(!str.empty())
			str += " / ";
		str += std::format("{}:{}", ip, port);
	}
	if(str.empty())
		str = std::format("0.0.0.0:{}", port);
	return str;
}

// 通过框架 IO 读取 ROM 内容（同时支持普通文件路径和 content URI）
static bool readRomData(ApplicationContext ctx, const std::string &uri, std::vector<uint8_t> &out, uint32_t &crc, uint64_t &size)
{
	out.clear();
	crc = 0;
	size = 0;
	try
	{
		auto file = ctx.openFileUri(uri, {.accessHint = IOAccessHint::All});
		if(!file)
			return false;
		auto span = file.buffer(IOBufferMode::Release);
		if(span.size() == 0 || span.size() > 64u * 1024 * 1024)
			return false;
		crc = CalcCRC32(0, span.data(), (uint32_t)span.size());
		size = span.size();
		out.assign(span.begin(), span.end());
		return true;
	}
	catch(...)
	{
		return false;
	}
}

// ROM 指纹：CRC32 + 文件大小（仅用于本地普通路径）
static std::pair<uint32_t, uint64_t> romFingerprint(const std::string &path)
{
	std::ifstream file{path, std::ios::binary};
	if(!file)
		return {0, 0};
	std::array<uint8_t, 32 * 1024> chunk{};
	uint32_t crc = 0;
	uint64_t total = 0;
	while(file)
	{
		file.read(reinterpret_cast<char*>(chunk.data()), chunk.size());
		auto bytes = std::streamsize{file.gcount()};
		if(bytes <= 0)
			break;
		crc = CalcCRC32(crc, chunk.data(), (uint32_t)bytes);
		total += (uint64_t)bytes;
	}
	return {crc, total};
}

enum : uint8_t { MSG_CHAT = 0x11, MSG_PING = 0x12, MSG_PONG = 0x13 };

static bool sendFrame(int fd, uint8_t type, const std::string &payload)
{
	uint8_t hdr[3]{type, (uint8_t)((payload.size() >> 8) & 0xFF), (uint8_t)(payload.size() & 0xFF)};
	if(!writeAll(fd, hdr, sizeof hdr))
		return false;
	return payload.empty() || writeAll(fd, payload.data(), payload.size());
}

static bool recvFrame(int fd, uint8_t &type, std::string &payload, int timeoutMs)
{
	uint8_t hdr[3]{};
	if(!readAll(fd, hdr, sizeof hdr, timeoutMs))
		return false;
	type = hdr[0];
	size_t len = ((size_t)hdr[1] << 8) | (size_t)hdr[2];
	payload.resize(len);
	return !len || readAll(fd, payload.data(), len, timeoutMs);
}

static void sendChatText(const std::string &text)
{
	auto &room = lanRoom();
	int fd = room.connFd.load();
	if(fd < 0)
		return;
	{
		std::scoped_lock lock{room.sendMtx};
		sendFrame(fd, MSG_CHAT, text);
	}
	room.pushChat("我：" + text);
}

// ---------- 聊天界面：全部用框架原生视图（AlertView / TextTableView / CollectTextInputView） ----------
static std::string chatHistoryText()
{
	auto &room = lanRoom();
	std::string out;
	size_t n = room.history.size();
	size_t start = n > 10 ? n - 10 : 0;
	for(size_t i = start; i < n; i++)
	{
		out += room.history[i];
		if(out.empty() || out.back() != '\n')
			out += '\n';
	}
	if(out.empty())
		out = "（暂无消息）";
	return out;
}

class LanChatLogView : public TextTableView, public MainAppHelper
{
public:
	LanChatLogView(ViewAttachParams attach):
		TextTableView{"聊天记录", attach, 8}
	{
		auto &room = lanRoom();
		size_t n = room.history.size();
		size_t start = n > 200 ? n - 200 : 0;
		for(size_t i = start; i < n; i++)
			appendItem(room.history[i], [](Input::Event){});
		if(!n)
			appendItem("（暂无消息）", [](Input::Event){});
	}

	bool inputEvent(const Input::Event &e, ViewInputEventParams p = {}) override
	{
		if(e.keyEvent() && e.keyEvent()->pushed(Input::DefaultKey::CANCEL))
		{
			// 关闭聊天记录后直接回到游戏
			app().showEmulation();
			dismiss();
			return true;
		}
		return TextTableView::inputEvent(e, p);
	}
};

class LanChatAlertView;
static LanChatAlertView *gChatAlert{};

class LanChatAlertView : public AlertView, public MainAppHelper
{
public:
	LanChatAlertView(ViewAttachParams attach):
		AlertView{attach, chatHistoryText(), 3}
	{
		item.emplace_back("发送消息…", attachParams(),
			[](TextMenuItem &, View &v, Input::Event e) -> bool
			{
				pushAndShowNewCollectTextInputView(v.attachParams(), e, "消息", "",
					[](CollectTextInputView &, const char *str) -> bool
					{
						if(str && *str)
						{
							sendChatText(str);
							// 刷新当前弹窗的消息（发送后输入框自动关闭，回到弹窗）
							if(gChatAlert)
								gChatAlert->refreshLog();
						}
						return true;
					});
				return false; // 不自动关闭聊天弹窗
			});
		item.emplace_back("聊天记录", attachParams(), [](View &v, Input::Event e)
		{
			v.pushAndShow(std::make_unique<LanChatLogView>(v.attachParams()), e);
		});
		item.emplace_back("关闭", attachParams(), [this](Input::Event)
		{
			app().showEmulation(); // 自动 dismiss 后回到游戏画面
		});
		gChatAlert = this;
	}

	~LanChatAlertView() override
	{
		if(gChatAlert == this)
			gChatAlert = nullptr;
	}

	void refreshLog()
	{
		setLabel(chatHistoryText());
		place();
	}

	bool inputEvent(const Input::Event &e, ViewInputEventParams p = {}) override
	{
		if(e.keyEvent() && e.keyEvent()->pushed(Input::DefaultKey::CANCEL))
		{
			// 按返回键关闭弹窗后直接回到游戏
			app().showEmulation();
			dismiss();
			return true;
		}
		return AlertView::inputEvent(e, p);
	}
};

static void lanIoLoop(int fd, LanRoom &room, bool isHost, uint32_t gen)
{
	if(room.gen.load() != gen)
	{
		::close(fd);
		return;
	}
	NetSync::onConnected(isHost);
	auto lastPing = std::chrono::steady_clock::now();
	while(room.connFd.load() == fd && room.gen.load() == gen)
	{
		pollfd pfd{fd, POLLIN, 0};
		int rc = ::poll(&pfd, 1, 500);
		if(rc < 0)
		{
			if(errno == EINTR)
				continue;
			break;
		}
		if(rc == 0)
		{
			// 空闲时也维持测速
			auto now = std::chrono::steady_clock::now();
			if(now - lastPing > std::chrono::seconds{2})
			{
				uint32_t stamp = (uint32_t)duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
				std::string payload(reinterpret_cast<const char*>(&stamp), sizeof stamp);
				std::scoped_lock lock{room.sendMtx};
				sendFrame(fd, MSG_PING, payload);
				lastPing = now;
			}
			continue;
		}
		uint8_t type{};
		std::string payload;
		if(!recvFrame(fd, type, payload, 2000))
			break;
		if(type == MSG_CHAT)
		{
			room.pushChat("2P：" + payload);
		}
		else if(type == MSG_PING)
		{
			std::scoped_lock lock{room.sendMtx};
			sendFrame(fd, MSG_PONG, payload);
		}
		else if(type == MSG_PONG && payload.size() == sizeof(uint32_t))
		{
			uint32_t stamp{};
			std::memcpy(&stamp, payload.data(), sizeof stamp);
			auto now = (uint32_t)duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
			int rtt = (int)(now - stamp);
			if(rtt >= 0 && rtt < 60000)
				room.latencyMs.store(rtt);
		}
		else
		{
			NetSync::onPacket(type, payload);
		}
		auto now = std::chrono::steady_clock::now();
		if(now - lastPing > std::chrono::seconds{2})
		{
			uint32_t stamp = (uint32_t)duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
			std::string payload2(reinterpret_cast<const char*>(&stamp), sizeof stamp);
			std::scoped_lock lock{room.sendMtx};
			sendFrame(fd, MSG_PING, payload2);
			lastPing = now;
		}
	}
	if(room.gen.load() == gen)
	{
		NetSync::onDisconnected();
		room.connFd.store(-1);
		room.setStatus("对方已断开");
	}
	::close(fd);
}


static void shutdownLanRoomImpl(EmuApp &app)
{
	auto &room = lanRoom();
	room.gen.fetch_add(1);             // 让旧连接线程的回调全部失效
	room.hosting = false;              // host 线程的 accept 轮询会退出
	if(room.connFd.load() >= 0)
		room.connFd.store(-1);         // lanIoLoop 轮询退出后自己 close(fd)
	if(room.listenFd >= 0)
	{
		::close(room.listenFd);        // 唤醒 host 线程的 poll，它退出后不会再 close 它
		room.listenFd = -1;
	}
	if(room.worker.joinable())
		room.worker.detach();          // 不 join：握手 readAll 最长 5 秒，避免卡住 UI
	NetSync::shared.netplayMode.store(false);
	NetSync::clearLuaScriptState();
	NetSync::onDisconnected();
	room.setStatus("");
	room.setClientStatus("");
	room.latencyMs.store(-1);
	app.pauseUnfocused = true;  // 恢复默认：失焦暂停
	app.pauseForViews = true;   // 打开界面恢复暂停
}

} // namespace

// 开机就注册聊天按钮回调（不能等 System Actions 第一次创建，否则第一次点 Chat 没反应）
void initLanChat(EmuApp &app)
{
	app.viewController().setChatOpenHandler([&app]()
	{
		app.pushAndShowModalView(std::make_unique<LanChatAlertView>(app.attachParams()));
	});
	app.netplayHostStateLoadedHook = [](){ NetSync::requestHostResync(); };
}

// 关闭/切换游戏时：关掉联机房间，恢复 pause 相关默认值
void shutdownLanRoom(EmuApp &app)
{
	shutdownLanRoomImpl(app);
	NetSync::shared.netplayMode.store(false);
	app.netplayActive = false;
	app.netplayHost = false;
}

// ===================== 联机帧同步（预测回滚）网络侧 =====================
namespace NetSync
{

Shared shared;

bool sendPacket(uint8_t type, const void *data, size_t size)
{
	if(size > 0xFFFF)
		return false;
	auto &room = lanRoom();
	int fd = room.connFd.load();
	if(fd < 0)
		return false;
	std::string payload(size, '\0');
	if(size)
		std::memcpy(payload.data(), data, size);
	std::scoped_lock lock{room.sendMtx};
	return sendFrame(fd, type, payload);
}

void onConnected(bool isHost)
{
	std::lock_guard lk(shared.mtx);
	shared.isHost = isHost;
	shared.connected = true;
	shared.active = true;
	shared.netplayMode.store(true);
	gApp().netplayActive = true;
	gApp().netplayHost = isHost;
	shared.state = isHost ? HOST_SEND_STATE : CLIENT_WAIT_STATE;
	shared.curFrame = 0;
	shared.needRollback = false;
	shared.rollbackFrame = 0;
	shared.localIn.fill(0);
	shared.remoteIn.fill(0);
	shared.remoteUsed.fill(0);
	shared.remoteHave.fill(0);
	shared.remoteTag.fill(0xFFFFFFFFu);
	shared.lastRemoteInput = 0;
	shared.stateData.clear();
	shared.stateTotal = 0;
	shared.stateGot = 0;
	shared.stateReady = false;
	shared.pendingCheats.clear();
	shared.pendingCheatsReady = false;
	shared.pendingLua.clear();
	shared.pendingLuaReady = false;
	shared.finalizedUpTo = 0;
	shared.lastChkSentFrame = 0;
	shared.chkCount = 0;
	shared.snapLen.fill(0);
	shared.rollbacks = 0;
	shared.cv.notify_all();
}

void onDisconnected()
{
	std::lock_guard lk(shared.mtx);
	shared.connected = false;
	shared.active = false;
	shared.state = NONE;
	shared.stateReady = false;
	shared.stateData.clear();
	shared.pendingCheats.clear();
	shared.pendingCheatsReady = false;
	shared.pendingLua.clear();
	shared.pendingLuaReady = false;
	if(!shared.isHost)
		shared.netplayMode.store(false);
	gApp().netplayActive = false;
	gApp().netplayHost = false;
	shared.cv.notify_all();
}

void onPacket(uint8_t type, const std::string &payload)
{
	std::lock_guard lk(shared.mtx);
	if(type == PKT_LUA)
	{
		if(payload.empty())
			return;
		shared.pendingLua.assign(payload.begin(), payload.end());
		shared.pendingLuaReady = true;
	}
	else if(type == PKT_INPUT_BATCH)
	{
		if(payload.size() != 6 || shared.state != RUNNING)
			return;
		uint32_t base{};
		std::memcpy(&base, payload.data(), 4);
		uint8_t in0 = (uint8_t)payload[4];
		uint8_t in1 = (uint8_t)payload[5];
		auto store = [&](uint32_t k, uint8_t in)
		{
			auto idx = k % RING_SIZE;
			shared.remoteIn[idx] = in;
			shared.remoteHave[idx] = 1;
			shared.remoteTag[idx] = k;
			if(k < shared.curFrame)
			{
				uint8_t used = shared.remoteUsed[idx];
				if(in != used && !shared.luaActive)
				{
					uint32_t dist = shared.curFrame - k;
					if(dist < SNAP_COUNT * 2)
					{
						if(!shared.needRollback || k < shared.rollbackFrame)
							shared.rollbackFrame = k;
						shared.needRollback = true;
					}
				}
			}
		};
		store(base, in0);
		store(base + 1, in1);
		shared.lastRemoteInput = in1;
		shared.cv.notify_all();
	}
	else if(type == PKT_STATE_BEGIN)
	{
		if(payload.size() < 4)
			return;
		uint32_t total{};
		std::memcpy(&total, payload.data(), 4);
		if(total == 0 || total > 64u * 1024 * 1024)
			return;
		shared.stateData.assign(total, 0);
		shared.stateTotal = total;
		shared.stateGot = 0;
		shared.stateReady = false;
		if(!shared.isHost && shared.connected)
		{
			// 初始对齐或主机重新对齐（读档/作弊变更）：客机进入等待新状态
			shared.state = CLIENT_WAIT_STATE;
			shared.needRollback = false;
			shared.cv.notify_all();
		}
	}
	else if(type == PKT_CHEATS)
	{
		// 主机作弊列表：先存下，等客机在帧边界载入新存档时一起应用
		shared.pendingCheats.assign(payload.begin(), payload.end());
		shared.pendingCheatsReady = true;
	}
	else if(type == PKT_STATE_CHUNK)
	{
		if(payload.size() <= 4 || !shared.stateTotal)
			return;
		uint32_t off{};
		std::memcpy(&off, payload.data(), 4);
		size_t len = payload.size() - 4;
		if(off > shared.stateTotal || len > shared.stateTotal - off)
			return;
		std::memcpy(shared.stateData.data() + off, payload.data() + 4, len);
		shared.stateGot += (uint32_t)len;
		if(shared.stateGot >= shared.stateTotal)
		{
			shared.stateReady = true;
			if(shared.state == CLIENT_WAIT_STATE)
				shared.state = CLIENT_LOAD_STATE;
			shared.cv.notify_all();
		}
	}
	else if(type == PKT_STATE_ACK)
	{
		if(shared.isHost && shared.state == HOST_WAIT_ACK)
		{
			shared.state = HOST_SEND_GO;
			shared.cv.notify_all();
		}
	}
	else if(type == PKT_GO)
	{
		if(!shared.isHost && shared.state == CLIENT_WAIT_GO)
		{
			shared.state = RUNNING;
			shared.cv.notify_all();
		}
	}
	else if(type == PKT_SYNC_CHK)
	{
		if(payload.size() != 8 || shared.isHost || shared.state != RUNNING)
			return;
		uint32_t cf{}, cc{};
		std::memcpy(&cf, payload.data(), 4);
		std::memcpy(&cc, payload.data() + 4, 4);
		if(shared.chkCount < Shared::CHK_SLOTS)
		{
			shared.chkFrame[shared.chkCount] = cf;
			shared.chkCrc[shared.chkCount] = cc;
			shared.chkCount++;
		}
	}
	else if(type == PKT_SYNC_REQ)
	{
		// 客机发现状态不一致：房主重新发作弊+存档对齐
		if(shared.isHost && shared.connected && shared.state != NONE)
		{
			shared.state = HOST_SEND_STATE;
			shared.needRollback = false;
			shared.cv.notify_all();
		}
	}
}

// 同步失败/超时：关闭当前连接，避免“本地已回单机但连接还在”的半开状态
void abortConnection()
{
	auto &room = lanRoom();
	room.setStatus("同步已停止");
	room.setClientStatus("同步已停止");
	int fd = room.connFd.load();
	if(fd >= 0)
		room.connFd.store(-1); // lanIoLoop 轮询退出后 close(fd)
}

// 主机读档或作弊变更后：触发重新对齐（发作弊列表 + 完整存档给客机）
void requestHostResync()
{
	std::lock_guard lk(shared.mtx);
	if(shared.connected && shared.isHost && shared.state != NONE)
	{
		shared.state = HOST_SEND_STATE;
		shared.needRollback = false;
		shared.cv.notify_all();
	}
}

void hostCheatsChanged()
{
	requestHostResync();
}

static void appendU16(std::vector<uint8_t> &v, uint16_t x);
static void appendU32(std::vector<uint8_t> &v, uint32_t x);

// 停止并重载 Lua 脚本（写临时文件后由 FCEUX 引擎加载；须在模拟线程或已挂起模拟线程时调用）
bool loadLuaScript(bool active, const std::vector<uint8_t> &source)
{
	FCEU_LuaStop();
	if(!active || source.empty())
		return true;
	try
	{
		auto ctx = gApp().appContext();
		auto dir = ctx.supportPath();
		if(!FS::exists(dir))
			FS::create_directory(dir);
		auto path = FS::pathString(dir, "nes-lua-current.lua");
		std::string pathStr{path};
		std::ofstream f{pathStr, std::ios::binary | std::ios::trunc};
		if(!f)
			return false;
		f.write(reinterpret_cast<const char*>(source.data()), (std::streamsize)source.size());
		f.close();
		return FCEU_LoadLuaCode(pathStr.c_str()) != 0;
	}
	catch(...)
	{
		return false;
	}
}

void sendLuaSnapshot()
{
	bool active = false;
	std::string name;
	std::vector<uint8_t> src;
	{
		std::lock_guard lk(shared.mtx);
		active = shared.luaActive;
		name = shared.luaName;
		src = shared.luaSource;
	}
	if(src.size() > 60000)
		src.resize(60000);
	std::vector<uint8_t> out;
	out.push_back(active ? 1 : 0);
	appendU16(out, (uint16_t)name.size());
	out.insert(out.end(), name.begin(), name.end());
	appendU32(out, (uint32_t)src.size());
	out.insert(out.end(), src.begin(), src.end());
	if(out.size() <= 0xFFFF)
		sendPacket(PKT_LUA, out.data(), out.size());
}

bool keepLanOnLoad()
{
	return lanRoom().joiningRoom.load();
}

void clearLuaScriptState()
{
	std::lock_guard lk(shared.mtx);
	shared.luaActive = false;
	shared.luaName.clear();
	shared.luaSource.clear();
	shared.pendingLua.clear();
	shared.pendingLuaReady = false;
}

void applyLuaPayload(const std::vector<uint8_t> &data)
{
	size_t pos = 0;
	auto need = [&](size_t n){ return pos + n <= data.size(); };
	auto readU16 = [&](uint16_t &v) -> bool
	{
		if(!need(2))
			return false;
		v = (uint16_t)data[pos] | ((uint16_t)data[pos + 1] << 8);
		pos += 2;
		return true;
	};
	auto readU32 = [&](uint32_t &v) -> bool
	{
		if(!need(4))
			return false;
		v = 0;
		for(int i = 0; i < 4; i++)
			v |= (uint32_t)data[pos + i] << (8 * i);
		pos += 4;
		return true;
	};
	if(!need(1))
		return;
	bool active = data[pos++] != 0;
	uint16_t nameLen = 0;
	if(!readU16(nameLen) || !need(nameLen))
		return;
	std::string name(reinterpret_cast<const char*>(data.data() + pos), nameLen);
	pos += nameLen;
	uint32_t srcLen = 0;
	if(!readU32(srcLen) || !need(srcLen))
		return;
	std::vector<uint8_t> src(data.begin() + pos, data.begin() + pos + srcLen);
	loadLuaScript(active, src);
	std::lock_guard lk(shared.mtx);
	shared.luaActive = active;
	shared.luaName = active ? name : std::string{};
	shared.luaSource = active ? std::move(src) : std::vector<uint8_t>{};
}

static void appendU16(std::vector<uint8_t> &v, uint16_t x)
{
	v.push_back((uint8_t)(x & 0xFF));
	v.push_back((uint8_t)(x >> 8));
}

static void appendU32(std::vector<uint8_t> &v, uint32_t x)
{
	for(int i = 0; i < 4; i++)
		v.push_back((uint8_t)((x >> (8 * i)) & 0xFF));
}

// 房主：把当前作弊列表打包发给客机（HOST_SEND_STATE 时调用，位于模拟线程）
void sendCheatsSnapshot()
{
	std::vector<uint8_t> out;
	size_t count = std::min<size_t>(cheats.size(), 0xFFFF);
	appendU16(out, (uint16_t)count);
	for(size_t ci = 0; ci < count; ci++)
	{
		auto &c = cheats[ci];
		std::string name = c.name;
		if(name.size() > 0xFFFF)
			name.resize(0xFFFF);
		appendU16(out, (uint16_t)name.size());
		out.insert(out.end(), name.begin(), name.end());
		out.push_back(c.status ? 1 : 0);
		size_t codeCount = std::min<size_t>(c.codes.size(), 0xFFFF);
		appendU16(out, (uint16_t)codeCount);
		for(size_t j = 0; j < codeCount; j++)
		{
			auto &code = c.codes[j];
			appendU16(out, (uint16_t)code.addr);
			out.push_back(code.val);
			appendU32(out, (uint32_t)code.compare);
			out.push_back((uint8_t)code.type);
		}
	}
	if(out.size() <= 0xFFFF)
		sendPacket(PKT_CHEATS, out.data(), out.size());
}

// 客机：应用房主发来的作弊列表（在模拟线程帧边界调用）
void applyCheatsPayload(const std::vector<uint8_t> &data)
{
	size_t pos = 0;
	auto need = [&](size_t n){ return pos + n <= data.size(); };
	auto readU16 = [&](uint16_t &v) -> bool
	{
		if(!need(2))
			return false;
		v = (uint16_t)data[pos] | ((uint16_t)data[pos + 1] << 8);
		pos += 2;
		return true;
	};
	auto readU32 = [&](uint32_t &v) -> bool
	{
		if(!need(4))
			return false;
		v = 0;
		for(int i = 0; i < 4; i++)
			v |= (uint32_t)data[pos + i] << (8 * i);
		pos += 4;
		return true;
	};
	uint16_t count = 0;
	if(!readU16(count))
		return;
	std::vector<CHEATF> list;
	list.reserve(count);
	for(uint16_t i = 0; i < count; i++)
	{
		uint16_t nameLen = 0;
		if(!readU16(nameLen) || !need(nameLen))
			return;
		CHEATF f;
		f.name.assign(reinterpret_cast<const char*>(data.data() + pos), nameLen);
		pos += nameLen;
		if(!need(1))
			return;
		f.status = data[pos++] ? 1 : 0;
		uint16_t codeCount = 0;
		if(!readU16(codeCount))
			return;
		f.codes.reserve(codeCount);
		for(uint16_t j = 0; j < codeCount; j++)
		{
			uint16_t addr = 0;
			uint32_t compare = 0;
			if(!readU16(addr) || !need(1))
				return;
			uint8_t val = data[pos++];
			if(!readU32(compare) || !need(1))
				return;
			uint8_t type = data[pos++];
			CHEATCODE code;
			code.addr = addr;
			code.val = val;
			code.compare = (int)compare;
			code.type = type;
			f.codes.push_back(code);
		}
		list.push_back(std::move(f));
	}
	cheats = std::move(list);
	syncCheats();
}

} // namespace NetSync

// ---- L+R 设置：读写独立小文件，完全绕开框架会话配置机制 ----
void saveLRActionSetting(ApplicationContext ctx, uint8_t value)
{
	try
	{
		auto dir = ctx.supportPath();
		if(!FS::exists(dir))
			FS::create_directory(dir); // 首次写时 files 目录可能还不存在
		auto f = ctx.openFileUri(FS::pathString(dir, "nes-lr-action.cfg"), OpenFlags::newFile());
		if(f)
			f.write(&value, 1);
	}
	catch(...)
	{
	}
}

void loadLRActionSetting(ApplicationContext ctx, NesSystem &sys)
{
	try
	{
		auto path = FS::pathString(ctx.supportPath(), "nes-lr-action.cfg");
		if(!ctx.fileUriExists(path)) // 首次启动文件不存在，直接跳过（不能让它抛异常）
			return;
		auto f = ctx.openFileUri(path);
		if(!f)
			return;
		uint8_t v{};
		if(f.read(&v, 1) == 1 && v <= 1)
			sys.optionLRAction = v;
	}
	catch(...)
	{
	}
}

// =======================================================
static bool isMovieFile(std::string_view name)
{
	auto endsWith = [&](std::string_view ext)
	{
		if(name.size() < ext.size())
			return false;
		auto tail = name.substr(name.size() - ext.size());
		for(size_t i = 0; i < ext.size(); i++)
		{
			char c = tail[i];
			if(c >= 'A' && c <= 'Z')
				c += 'a' - 'A';
			if(c != ext[i])
				return false;
		}
		return true;
	};
	return endsWith(".fm2") || endsWith(".fm") || endsWith(".fm3");
}

class TasPlayModeView : public TableView, public MainAppHelper
{
	std::string path;
	TextMenuItem readOnlyItem, readWriteItem;
	std::array<MenuItem*, 2> menuItem{&readOnlyItem, &readWriteItem};

	void start(bool readOnly)
	{
		std::string err;
		if(NesTas::startPlayback(app(), path, readOnly, err))
		{
			app().audio.open();
			app().showEmulation();
			app().startAudio();
		}
		else
			app().postMessage(3, true, err);
	}

public:
	TasPlayModeView(ViewAttachParams attach, std::string path):
		TableView{"播放模式", attach, menuItem},
		path{std::move(path)},
		readOnlyItem{"只读播放", attach, [this](Input::Event e){ start(true); }},
		readWriteItem{"可读写播放", attach, [this](Input::Event e){ start(false); }}
	{}
};

class RecentTasMoviesView : public TextTableView, public MainAppHelper
{
	std::vector<NesTas::RecentMovie> entries;

public:
	RecentTasMoviesView(ViewAttachParams attach): TextTableView{"最近录制", attach, 16}
	{
		entries = NesTas::recentMovies();
		if(entries.empty())
		{
			appendItem("暂无录制", [](const Input::Event &){});
			if(!textItem.empty())
				textItem.back().setActive(false);
		}
		else
		{
			for(size_t i = 0; i < entries.size(); i++)
			{
				appendItem(entries[i].name, [this, i](const Input::Event &ev)
				{
					pushAndShow(makeView<TasPlayModeView>(entries[i].path), ev);
				});
			}
		}
	}
};

class TasSpeedView : public TextTableView, public MainAppHelper
{
public:
	TasSpeedView(ViewAttachParams attach): TextTableView{"变速", attach, 7}
	{
		static constexpr std::array speeds{0.125, 0.25, 0.5, 1., 2., 4., 8.};
		for(double s : speeds)
		{
			appendItem(std::format("{:g}x", s), [this, s](const Input::Event &)
			{
				NesTas::setSpeed(app(), s);
				dismiss();
			});
		}
	}
};

class TasPlayMenuView : public TableView, public MainAppHelper
{
	TextMenuItem recentItem, openItem;
	std::array<MenuItem*, 2> menuItem{&recentItem, &openItem};

public:
	TasPlayMenuView(ViewAttachParams attach):
		TableView{"播放 .fm2", attach, menuItem},
		recentItem{"最近录制", attach, [this](Input::Event e){ pushAndShow(makeView<RecentTasMoviesView>(), e); }},
		openItem{"打开文件", attach, [this](Input::Event e){ pickFile(e); }}
	{}

	void pickFile(const Input::Event &e)
	{
		auto picker = std::make_unique<FilePicker>(attachParams(), FSPicker::Mode::FILE,
			NameFilterFunc{&isMovieFile}, e, false);
		picker->setPath(app().contentSearchPath);
		picker->setOnSelectPath([this](FSPicker &, CStringView path, std::string_view, const Input::Event &ev)
		{
			std::string filePath{path.data(), path.size()};
			pushAndShow(makeView<TasPlayModeView>(std::move(filePath)), ev);
		});
		pushAndShow(std::move(picker), e, false);
	}
};

class TasMenuView : public TableView, public MainAppHelper
{
	TextMenuItem playItem, recordItem, pauseItem, speedItem;
	std::array<MenuItem*, 4> menuItem{&playItem, &recordItem, &pauseItem, &speedItem};

public:
	TasMenuView(ViewAttachParams attach):
		TableView{"TAS 编辑", attach, menuItem},
		playItem{"播放 .fm2", attach, [this](Input::Event e){ pushAndShow(makeView<TasPlayMenuView>(), e); }},
		recordItem{"录制 .fm2", attach, [this](Input::Event e){ toggleRecord(); }},
		pauseItem{"暂停", attach, [this](Input::Event e){ togglePause(); }},
		speedItem{"变速", attach, [this](Input::Event e){ pushAndShow(makeView<TasSpeedView>(), e); }}
	{
		refresh();
	}

	void onShow() override
	{
		TableView::onShow();
		refresh();
	}

	void refresh()
	{
		recordItem.compile(NesTas::isRecording() ? std::string{"停止录制"} : std::string{"录制 .fm2"});
		pauseItem.compile(NesTas::isPaused() ? std::string{"继续"} : std::string{"暂停"});
		speedItem.compile(std::format("变速（{:g}x）", NesTas::currentSpeed()));
	}

	void toggleRecord()
	{
		if(NesTas::isRecording())
		{
			NesTas::stopRecording(app());
			refresh();
		}
		else
		{
			std::string path, err;
			if(NesTas::startRecording(app(), path, err))
			{
				app().audio.open();
				app().showEmulation();
				app().startAudio(); // 确保录制开始后音频流已恢复
			}
			else
				app().postMessage(3, true, err);
		}
	}

	void togglePause()
	{
		NesTas::setPaused(!NesTas::isPaused());
		refresh();
	}
};

class LuaScriptView : public TableView, public MainAppHelper
{
	TextMenuItem select, reload, stop;
	std::array<MenuItem*, 3> menuItem{&select, &reload, &stop};

	static bool isLuaFile(std::string_view name)
	{
		if(name.size() < 4)
			return false;
		auto ext = name.substr(name.size() - 4);
		return ext[0] == '.' && (ext[1] == 'l' || ext[1] == 'L')
			&& (ext[2] == 'u' || ext[2] == 'U') && (ext[3] == 'a' || ext[3] == 'A');
	}

public:
	LuaScriptView(ViewAttachParams attach):
		TableView{"Lua 脚本", attach, menuItem},
		select{"选择脚本文件…", attach, [this](const Input::Event &e){ pickFile(e); }},
		reload{"重新加载脚本", attach, [this](const Input::Event &e){ reloadScript(); }},
		stop{"停止脚本", attach, [this](const Input::Event &e){ stopScript(); }}
	{
		refresh();
	}

	void onShow() override
	{
		TableView::onShow();
		refresh();
	}

	void refresh()
	{
		bool has = false;
		{
			std::lock_guard lk(NetSync::shared.mtx);
			has = NetSync::shared.luaActive;
		}
		reload.setActive(has);
		stop.setActive(has);
	}

	void pickFile(const Input::Event &e)
	{
		auto picker = std::make_unique<FilePicker>(attachParams(), FSPicker::Mode::FILE,
			NameFilterFunc{&isLuaFile}, e, false);
		picker->setPath(app().contentSearchPath);
		picker->setOnSelectPath([this](FSPicker &, CStringView path, std::string_view, const Input::Event &)
		{
			loadScriptFile(std::string{path.data(), path.size()});
		});
		pushAndShow(std::move(picker), e, false); // FSPicker 自带路径标题栏，不需要额外 Nav 标题栏
	}

	void loadScriptFile(std::string path)
	{
		std::ifstream f{path, std::ios::binary};
		if(!f)
		{
			app().postMessage(3, true, "无法读取脚本文件");
			return;
		}
		f.seekg(0, std::ios::end);
		auto size = f.tellg();
		if(size <= 0 || size > 58000)
		{
			app().postMessage(3, true, size > 58000 ? "脚本文件过大（上限 58KB）" : "脚本文件为空");
			return;
		}
		f.seekg(0, std::ios::beg);
		std::vector<uint8_t> data((size_t)size);
		if(!f.read(reinterpret_cast<char*>(data.data()), size))
		{
			app().postMessage(3, true, "无法读取脚本文件");
			return;
		}
		auto slash = path.find_last_of('/');
		std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
		applyNewScript(true, std::move(data), name);
		app().showEmulation(); // 选好脚本后直接退出菜单回到游戏
	}

	void reloadScript()
	{
		bool active = false;
		std::string name;
		std::vector<uint8_t> data;
		{
			std::lock_guard lk(NetSync::shared.mtx);
			active = NetSync::shared.luaActive;
			name = NetSync::shared.luaName;
			data = NetSync::shared.luaSource;
		}
		if(!active || data.empty())
		{
			app().postMessage(3, true, "当前没有 Lua 脚本");
			return;
		}
		applyNewScript(true, std::move(data), name);
	}

	void stopScript()
	{
		applyNewScript(false, {}, {});
	}

	void applyNewScript(bool active, std::vector<uint8_t> data, std::string name)
	{
		auto &shared = NetSync::shared;
		bool inSync = false;
		{
			std::lock_guard lk(shared.mtx);
			shared.luaActive = active;
			shared.luaSource = data;
			shared.luaName = name;
			if(shared.connected && shared.isHost && shared.state != NetSync::NONE)
			{
				shared.state = NetSync::HOST_SEND_STATE;
				shared.needRollback = false;
				shared.cv.notify_all();
				inSync = true;
			}
		}
		if(!inSync)
		{
			bool ok = true;
			{
				auto suspendCtx = app().suspendEmulationThread();
				ok = NetSync::loadLuaScript(active, data);
			}
			if(active)
				app().postMessage(3, ok ? std::format("已加载脚本：{}", name) : "脚本加载失败，请检查语法");
			else
				app().postMessage(2, false, "脚本已停止");
		}
		refresh();
	}
};
class CustomSystemActionsView : public SystemActionsView
{
private:
	TextMenuItem fdsControl
	{
		u"", attachParams(),
		[this](Input::Event e) { pushAndShow(makeView<FDSControlView>(), e); }
	};

	void refreshFDSItem()
	{
		if(!isFDS)
			return;
		if(!FCEU_FDSInserted())
			fdsControl.compile("FDS 控制（无磁盘）");
		else
			fdsControl.compile(std::format("FDS 控制（磁盘 {}:{}）", (FCEU_FDSCurrentSide() >> 1) + 1, (FCEU_FDSCurrentSide() & 1) ? 'B' : 'A'));
	}

	TextMenuItem options
	{
		"主机选项", attachParams(),
		[this](Input::Event e) { pushAndShow(makeView<ConsoleOptionView>(), e); }
	};

	TextMenuItem hostOnLan
	{
		"创建局域网房间", attachParams(),
		[this](Input::Event e) { promptHostPort(e); }
	};

	void promptHostPort(Input::Event e)
	{
		pushAndShowNewCollectValueInputView<const char*>(attachParams(), e, "端口号（1-65535）", "7777",
			[this](CollectTextInputView &, auto text)
			{
				std::string portStr{std::string_view{text}};
				bool digitsOk = !portStr.empty() && portStr.size() <= 5;
				for(char c : portStr)
				{
					if(c < '0' || c > '9')
					{
						digitsOk = false;
						break;
					}
				}
				int port = digitsOk ? std::atoi(portStr.c_str()) : -1;
				if(port <= 0 || port > 65535)
				{
					app().postMessage("端口无效");
					return false;
				}
				startLanHost((uint16_t)port);
				return true;
			});
	}

	TextMenuItem luaScript
	{
		"Lua 脚本", attachParams(),
		[this](Input::Event e) { pushAndShow(makeView<LuaScriptView>(), e); }
	};

	TextMenuItem tasMenu
	{
		"TAS 编辑", attachParams(),
		[this](Input::Event e) { pushAndShow(makeView<TasMenuView>(), e); }
	};

	// ---------- 房主：对局域网开放 ----------
	void startLanHost(uint16_t port)
	{
		auto &room = lanRoom();
		NesTas::prepareForNetplay(app());
		if(room.hosting)
		{
			app().postMessage(4, false, std::format("局域网房间已开启，端口 {}", room.port));
			return;
		}
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if(fd < 0)
		{
			app().postMessage(4, false, std::format("无法创建套接字（errno {}）", errno));
			return;
		}
		int yes = 1;
		setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_ANY);
		addr.sin_port = htons(port);
		if(bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0 || listen(fd, 8) < 0)
		{
			::close(fd);
			app().postMessage(4, false, std::format("无法打开端口 {}（errno {}）", port, errno));
			return;
		}
		room.listenFd = fd;
		room.port = port;
		room.hosting = true;
		NetSync::shared.netplayMode.store(true);
		room.setStatus(std::format("开启于 {}", roomAddressStr(port)));
		app().pauseForViews = false; // 联机期间打开界面也不暂停
		app().pauseUnfocused = false; // 联机期间不要因失焦暂停
		app().postMessage(4, false, std::format("局域网房间已开启\n{}", roomAddressStr(port)));
		if(room.worker.joinable())
			room.worker.detach();
		uint32_t myGen = ++room.gen;
		room.worker = std::thread{[appPtr = &app(), myGen]()
		{
			auto &room = lanRoom();
			while(room.hosting && room.gen.load() == myGen)
			{
				pollfd pfd{room.listenFd, POLLIN, 0};
				if(::poll(&pfd, 1, 250) <= 0)
					continue;
				sockaddr_in peer{};
				socklen_t peerLen = sizeof peer;
				int client = ::accept(room.listenFd, reinterpret_cast<sockaddr*>(&peer), &peerLen);
				if(client < 0)
					continue;
				if(room.gen.load() != myGen)
				{
					::close(client);
					break;
				}
				int nodelay = 1;
				setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof nodelay);
				char ipBuf[INET_ADDRSTRLEN]{};
				inet_ntop(AF_INET, &peer.sin_addr, ipBuf, sizeof ipBuf);
				HelloPacket hello{};
				if(!readAll(client, &hello, sizeof hello, 10000))
				{
					::close(client);
					continue;
				}
				std::vector<uint8_t> romData;
				uint32_t crc = 0;
				uint64_t size = 0;
				bool romReadOk = readRomData(appPtr->appContext(), std::string{appPtr->system().contentLocation()}, romData, crc, size);
				// crc=0,size=0 表示客机请求下载房主的 ROM
				bool romRequest = (hello.magic == HelloPacket{}.magic && hello.crc == 0 && hello.size == 0);
				if(romRequest)
				{
					if(!romReadOk || !size || size > 0xFFFFFFFFull)
					{
						sendHelloReply(client, std::format("房主无法读取 ROM 文件（{}）", std::string{appPtr->system().contentLocation()}));
						::close(client);
						room.setStatus(std::format("已拒绝 {}（无法读取 ROM）", ipBuf));
						continue;
					}
					std::string fileName{appPtr->system().contentFileName()};
					RomTransferHeader hdr{};
					std::memcpy(hdr.magic, "NESROM01", 8);
					hdr.crc = crc;
					hdr.size = (uint32_t)size;
					uint16_t nameLen = (uint16_t)std::min<size_t>(fileName.size(), sizeof hdr.name);
					hdr.nameLen = nameLen;
					std::memcpy(hdr.name, fileName.data(), nameLen);
					bool sendOk = writeAll(client, &hdr, sizeof hdr);
					if(sendOk)
						sendOk = writeAll(client, romData.data(), romData.size());
					if(!sendOk)
					{
						::close(client);
						continue;
					}
					// 等客机加载完下载的 ROM 后发来指纹确认
					HelloPacket confirm{};
					if(!readAll(client, &confirm, sizeof confirm, 30000))
					{
						::close(client);
						room.setStatus("客机未确认 ROM");
						continue;
					}
					if(confirm.magic != HelloPacket{}.magic || confirm.crc != crc || confirm.size != size)
					{
						sendHelloReply(client, std::format("ROM 不同，无法连接\n房主 {:08X}/{} 对方 {:08X}/{}", crc, (unsigned long long)size, (unsigned long long)confirm.crc, (unsigned long long)confirm.size));
						::close(client);
						room.setStatus(std::format("已拒绝 {}（ROM 不同）", ipBuf));
						continue;
					}
					sendHelloReply(client, "ROM OK");
					room.connFd.store(client);
					room.setStatus(std::format("2P 已连接（{}）", ipBuf));
					lanIoLoop(client, room, true, myGen);
					continue;
				}
				if(!romReadOk)
				{
					sendHelloReply(client, "房主无法读取 ROM 文件");
					::close(client);
					room.setStatus(std::format("已拒绝 {}（无法读取 ROM）", ipBuf));
					continue;
				}
				if(hello.magic != HelloPacket{}.magic || hello.crc != crc || hello.size != size)
				{
					sendHelloReply(client, std::format("ROM 不同，无法连接\n房主 {:08X}/{} 对方 {:08X}/{}", crc, (unsigned long long)size, (unsigned long long)hello.crc, (unsigned long long)hello.size));
					::close(client);
					room.setStatus(std::format("已拒绝 {}（ROM 不同 {:08X}/{})", ipBuf, crc, (unsigned long long)size));
					continue;
				}
				sendHelloReply(client, "ROM OK");
				room.connFd.store(client);
				room.setStatus(std::format("2P 已连接（{}）", ipBuf));
				lanIoLoop(client, room, true, myGen);
			}
		}};
		// 等端口输入框关闭后，再由主线程切回游戏（等待对端加入，握手后自动开始同步）
		app().runOnMainThread([appPtr = &app()](auto)
		{
			appPtr->showEmulation();
		});
	}

public:
	CustomSystemActionsView(ViewAttachParams attach): SystemActionsView{attach, true}
	{
		if(isFDS)
			item.emplace_back(&fdsControl);
		item.emplace_back(&options);
		if(AppMeta::hasCheats)
			item.emplace_back(&cheats);
		item.emplace_back(&reset);
		item.emplace_back(&autosaveSlot);
		item.emplace_back(&revertAutosave);
		item.emplace_back(&autosaveNow);
		item.emplace_back(&stateSlot);
		item.emplace_back(&inputOverrides);
		if constexpr(Config::envIsAndroid)
			item.emplace_back(&addLauncherIcon);
		item.emplace_back(&screenshot);
		item.emplace_back(&resetSessionOptions);
		item.emplace_back(&hostOnLan);
		item.emplace_back(&luaScript);
		item.emplace_back(&tasMenu);
		item.emplace_back(&close);
	}

	void onShow() override
	{
		SystemActionsView::onShow();
		refreshFDSItem();
		if(!lanRoom().hosting && lanRoom().connFd.load() < 0)
		{
			app().pauseUnfocused = true; // 未联机时恢复默认（失焦暂停）
			app().pauseForViews = true;
		}
		else
		{
			app().pauseUnfocused = false; // 联机期间失焦不暂停（弹键盘等）
			app().pauseForViews = false;  // 联机期间打开界面也不暂停
		}
		if(lanRoom().hosting)
			lanRoom().setStatus(std::format("开启于 {}", roomAddressStr(lanRoom().port)));
		auto hostStatus = lanRoom().getStatus();
		hostOnLan.compile(hostStatus.empty() ? std::string{"创建局域网房间"} : std::format("创建局域网房间（{}）", hostStatus));
		bool netLock = app().netplayActive;
		luaScript.setActive(!netLock || app().netplayHost);
		bool luaAct = false;
		std::string luaName;
		{
			std::lock_guard lk(NetSync::shared.mtx);
			luaAct = NetSync::shared.luaActive;
			luaName = NetSync::shared.luaName;
		}
		luaScript.compile(luaAct ? std::format("Lua 脚本（{}）", luaName) : std::string{"Lua 脚本"});
		tasMenu.setActive(!netLock); // 联机时禁用 TAS
	}
};
class CustomSystemOptionView : public SystemOptionView, public MainAppHelper
{
	using MainAppHelper::app;
	using MainAppHelper::system;

	BoolMenuItem skipFdcAccess
	{
		"快进磁盘读写", attachParams(),
		system().fastForwardDuringFdsAccess,
		[this](BoolMenuItem &item)
		{
			system().fastForwardDuringFdsAccess = item.flipBoolValue(*this);
		}
	};

	TextMenuItem lrActionItem[2]
	{
		{"允许 L+R",   attachParams(), {.id = 0}},
		{"禁止 L+R", attachParams(), {.id = 1}},
	};
	MultiChoiceMenuItem lrAction
	{
		"L+R 设置", attachParams(),
		MenuId{system().optionLRAction},
		lrActionItem,
		{
			.defaultItemOnSelect = [this](TextMenuItem &item)
			{
				system().optionLRAction = (uint8_t)item.id.val;
				saveLRActionSetting(attachParams().appContext(), (uint8_t)item.id.val); // 直接写小文件
			}
		},
	};

public:
	CustomSystemOptionView(ViewAttachParams attach): SystemOptionView{attach, true}
	{
		loadStockItems();
		item.emplace_back(&skipFdcAccess);
		item.emplace_back(&lrAction);
	}
};

static std::string codeCompareToString(int compare) { return compare != -1 ? std::format("{:x}", compare) : std::string{}; }

class EditCheatView;

class EditRamCheatView: public TableView, public EmuAppHelper
{
public:
	EditRamCheatView(ViewAttachParams, Cheat&, CheatCode&, EditCheatView&);

private:
	CheatCode& code;
	EditCheatView& editCheatView;
	DualTextMenuItem addr, value, comp;
	TextMenuItem remove;
};

class EditCheatView : public BaseEditCheatView
{
public:
	EditCheatView(ViewAttachParams attach, Cheat& cheat, BaseEditCheatsView& editCheatsView):
		BaseEditCheatView
		{
			"编辑作弊码",
			attach,
			cheat,
			editCheatsView
		},
		addGG
		{
			"再添加一条代码", attach,
			[this](const Input::Event& e) { addNewCheatCode("输入 Game Genie 代码", e, 1); }
		},
		addRAM
		{
			"再添加一个补丁", attach,
			[this](const Input::Event& e) { addNewCheatCode("输入 RAM 地址（十六进制）", e, 0); }
		}
	{
		loadItems();
	}

	void loadItems()
	{
		codes.clear();
		system().forEachCheatCode(*cheatPtr, [this](CheatCode& c, std::string_view code)
		{
			codes.emplace_back("代码", code, attachParams(), [this, &c](const Input::Event& e)
			{
				if(c.type)
				{
					pushAndShowNewCollectValueInputView<const char*, ScanValueMode::AllowBlank>(attachParams(), e, "输入 Game Genie 代码", toGGString(c),
						[this, &c](CollectTextInputView&, auto str) { return modifyCheatCode(c, {str, 1}); });
				}
				else
				{
					pushAndShow(makeView<EditRamCheatView>(*cheatPtr, c, *this), e);
				}
			});
			return true;
		});
		items.clear();
		items.emplace_back(&name);
		for(auto& c: codes)
		{
			items.emplace_back(&c);
		}
		items.emplace_back(&addGG);
		items.emplace_back(&addRAM);
		items.emplace_back(&remove);
	}

private:
	TextMenuItem addGG, addRAM;
};

class EditCheatsView : public BaseEditCheatsView
{
public:
	EditCheatsView(ViewAttachParams attach, CheatsView& cheatsView):
		BaseEditCheatsView
		{
			attach,
			cheatsView,
			[this](ItemMessage msg) -> ItemReply
			{
				return msg.visit(overloaded
				{
					[&](const ItemsMessage &m) -> ItemReply { return 2 + ::cheats.size(); },
					[&](const GetItemMessage &m) -> ItemReply
					{
						switch(m.idx)
						{
							case 0: return &addGG;
							case 1: return &addRAM;
							default: return &cheats[m.idx - 2];
						}
					},
				});
			}
		},
		addGG
		{
			"添加 Game Genie 代码", attachParams(),
			[this](const Input::Event& e) { addNewCheat("输入 Game Genie 代码", e, 1); }
		},
		addRAM
		{
			"添加内存补丁", attachParams(),
			[this](const Input::Event& e) { addNewCheat("输入 RAM 地址（十六进制）", e, 0); }
		} {}

private:
	TextMenuItem addGG, addRAM;
};

EditRamCheatView::EditRamCheatView(ViewAttachParams attach, Cheat& cheat_, CheatCode& code_, EditCheatView& editCheatView_):
	TableView
	{
		"编辑内存补丁",
		attach,
		[this](ItemMessage msg) -> ItemReply
		{
			return msg.visit(overloaded
			{
				[&](const ItemsMessage &m) -> ItemReply { return 4u; },
				[&](const GetItemMessage &m) -> ItemReply
				{
					switch(m.idx)
					{
						case 0: return &addr;
						case 1: return &value;
						case 2: return &comp;
						case 3: return &remove;
						default: std::unreachable();
					}
				},
			});
		}
	},
	code{code_},
	editCheatView{editCheatView_},
	addr
	{
		"地址",
		std::format("{:x}", code_.addr),
		attach,
		[this](const Input::Event& e)
		{
			pushAndShowNewCollectValueInputView<const char*>(attachParams(), e, "输入 4 位十六进制", std::format("{:x}", code.addr),
				[this](CollectTextInputView&, auto str)
				{
					unsigned a = parseHex(str);
					if(a > 0xFFFF)
					{
						app().postMessage(true, "输入无效");
						return false;
					}
					code.addr = a;
					syncCheats();
					addr.set2ndName(str);
					addr.place();
					editCheatView.loadItems();
					return true;
				});
		}
	},
	value
	{
		"数值",
		std::format("{:x}", code_.val),
		attach,
		[this](const Input::Event& e)
		{
			pushAndShowNewCollectValueInputView<const char*>(attachParams(), e, "输入 2 位十六进制", std::format("{:x}", code.val),
				[this](CollectTextInputView&, auto str)
				{
					unsigned a = parseHex(str);
					if(a > 0xFF)
					{
						app().postMessage(true, "数值无效");
						return false;
					}
					code.val = a;
					syncCheats();
					value.set2ndName(str);
					value.place();
					editCheatView.loadItems();
					return true;
				});
		}
	},
	comp
	{
		"比较值",
		codeCompareToString(code_.compare),
		attach,
		[this](const Input::Event& e)
		{
			pushAndShowNewCollectValueInputView<const char*, ScanValueMode::AllowBlank>(attachParams(), e, "输入 2 位十六进制或留空", codeCompareToString(code.compare),
				[this](CollectTextInputView &, const char *str)
				{
					if(strlen(str))
					{
						unsigned a = parseHex(str);
						if(a > 0xFF)
						{
							app().postMessage(true, "数值无效");
							return true;
						}
						code.compare = a;
						comp.set2ndName(str);
					}
					else
					{
						code.compare = -1;
						comp.set2ndName();
					}
					syncCheats();
					comp.place();
					editCheatView.loadItems();
					return true;
				});
		}
	},
	remove
	{
		"删除", attach,
		[this](const Input::Event& e)
		{
			pushAndShowModal(makeView<YesNoAlertView>("确定删除这个补丁？",
				YesNoAlertView::Delegates{.onYes = [this]{ editCheatView.removeCheatCode(code); dismiss(); }}), e);
		}
	} {}

static void lanConnectToRoom(EmuApp &app, std::string ip, uint16_t port)
{
	auto &room = lanRoom();
	NesTas::prepareForNetplay(app);
	app.pauseUnfocused = false; // 进入多人游戏：不因失焦暂停
	app.pauseForViews = false;  // 联机期间打开界面也不暂停
	NetSync::shared.netplayMode.store(true);
	room.setClientStatus(std::format("正在连接 {}:{}", ip, port));
	app.postMessage(4, false, std::format("正在连接 {}:{}", ip, port));
	if(room.worker.joinable())
		room.worker.detach();
	uint32_t myGen = ++room.gen;
	room.joiningRoom.store(true);
	room.romLoadDone.store(false);
	EmuApp *appPtr = &app;
	room.worker = std::thread{[appPtr, ip, port, myGen]()
	{
		auto &room = lanRoom();
		auto fail = [&](std::string msg)
		{
			room.setClientStatus(std::move(msg));
			if(room.gen.load() == myGen)
			{
				NetSync::shared.netplayMode.store(false);
				room.joiningRoom.store(false);
			}
			appPtr->runOnMainThread([appPtr](auto)
			{
				auto msg2 = lanRoom().getClientStatus();
				appPtr->pauseUnfocused = true;
				appPtr->pauseForViews = true;
				if(!msg2.empty())
					appPtr->postMessage(8, true, msg2);
			});
		};
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if(fd < 0)
		{
			fail(std::format("socket() 失败（errno {}）", errno));
			return;
		}
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_port = htons(port);
		if(inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1)
		{
			::close(fd);
			fail("IP 地址无效");
			return;
		}
		auto flags = fcntl(fd, F_GETFL, 0);
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
		if(rc < 0 && errno == EINPROGRESS)
		{
			pollfd pfd{fd, POLLOUT, 0};
			if(::poll(&pfd, 1, 20000) <= 0)
			{
				::close(fd);
				fail("连接超时");
				return;
			}
			int err = 0;
			socklen_t len = sizeof err;
			getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
			if(err)
			{
				::close(fd);
				fail(std::format("连接失败（errno {}）", err));
				return;
			}
		}
		else if(rc < 0)
		{
			::close(fd);
			fail(std::format("连接失败（errno {}）", errno));
			return;
		}
		if(room.gen.load() != myGen)
		{
			::close(fd);
			return;
		}
		int nodelay = 1;
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof nodelay);
		// 1) 发送 ROM 请求（空指纹）
		HelloPacket req{};
		req.crc = 0;
		req.size = 0;
		if(!writeAll(fd, &req, sizeof req))
		{
			::close(fd);
			fail("发送握手失败");
			return;
		}
		// 2) 读 160 字节回复：ROM 传输头或错误文本
		char hdrBuf[helloReplySize]{};
		if(!readAll(fd, hdrBuf, helloReplySize, 12000))
		{
			::close(fd);
			fail("房主无响应");
			return;
		}
		if(std::string_view{hdrBuf, 8} != "NESROM01")
		{
			::close(fd);
			std::string errText{hdrBuf, strnlen(hdrBuf, helloReplySize)};
			fail(errText.empty() ? std::string{"房主拒绝连接"} : errText);
			return;
		}
		RomTransferHeader hdr{};
		std::memcpy(&hdr, hdrBuf, sizeof hdr);
		if(!hdr.size || hdr.size > 64u * 1024 * 1024)
		{
			::close(fd);
			fail("ROM 文件大小无效");
			return;
		}
		std::string fileName{hdr.name, std::min<size_t>(hdr.nameLen, sizeof hdr.name)};
		auto slash = fileName.find_last_of('/');
		if(slash != std::string::npos)
			fileName = fileName.substr(slash + 1);
		auto bslash = fileName.find_last_of('\\');
		if(bslash != std::string::npos)
			fileName = fileName.substr(bslash + 1);
		if(fileName.empty() || fileName == "." || fileName == "..")
			fileName = "lan-rom.nes";
		if(!AppMeta::defaultFsFilter(fileName))
			fileName += ".nes";
		std::string savePath;
		try
		{
			auto ctx = appPtr->appContext();
			auto dir = ctx.supportPath();
			if(!FS::exists(dir))
				FS::create_directory(dir);
			savePath = std::string{FS::pathString(dir, "lan-rom-" + fileName)};
		}
		catch(...)
		{
			::close(fd);
			fail("无法创建 ROM 保存路径");
			return;
		}
		std::ofstream of{savePath, std::ios::binary | std::ios::trunc};
		if(!of)
		{
			::close(fd);
			fail("无法保存 ROM 文件");
			return;
		}
		uint32_t calcCrc = 0;
		uint32_t got = 0;
		std::array<uint8_t, 64 * 1024> buf{};
		while(got < hdr.size)
		{
			size_t want = std::min<size_t>(buf.size(), (size_t)(hdr.size - got));
			if(!readAll(fd, buf.data(), want, 15000))
			{
				of.close();
				::close(fd);
				fail("ROM 传输中断");
				return;
			}
			calcCrc = CalcCRC32(calcCrc, buf.data(), (uint32_t)want);
			of.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(want));
			got += (uint32_t)want;
			if(room.gen.load() != myGen)
			{
				of.close();
				::close(fd);
				return;
			}
		}
		of.close();
		if(calcCrc != hdr.crc)
		{
			::close(fd);
			fail("ROM 传输校验失败");
			return;
		}
		// 3) 由主线程加载下载的 ROM 并运行
		{
			std::lock_guard lk(room.mtx);
			room.pendingRomPath = savePath;
			room.pendingRomName = fileName;
		}
		room.romLoadDone.store(false);
		room.romLoadGen.store(myGen);
		appPtr->runOnMainThread([appPtr](auto)
		{
			std::string path, name;
			{
				auto &room = lanRoom();
				std::lock_guard lk(room.mtx);
				path = room.pendingRomPath;
				name = room.pendingRomName;
			}
			if(path.empty())
				return;
			appPtr->createSystemWithMedia({}, path.c_str(), name, Input::KeyEvent{}, {}, appPtr->attachParams(),
				[appPtr](const Input::Event &ev)
				{
					appPtr->recentContent.add(appPtr->system());
					appPtr->launchSystem(ev);
					auto &room = lanRoom();
					if(room.romLoadGen.load() == room.gen.load())
						room.romLoadDone.store(true);
				});
		});
		for(int i = 0; i < 300; i++)
		{
			if(room.gen.load() != myGen)
			{
				::close(fd);
				return;
			}
			if(room.romLoadDone.load())
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		if(!room.romLoadDone.load())
		{
			::close(fd);
			fail("加载 ROM 超时");
			return;
		}
		// 4) 加载完成后用下载数据指纹确认握手
		HelloPacket hello{};
		hello.crc = calcCrc;
		hello.size = got;
		if(!writeAll(fd, &hello, sizeof hello))
		{
			::close(fd);
			fail("发送握手失败");
			return;
		}
		char reply[helloReplySize]{};
		if(!readAll(fd, reply, helloReplySize, 15000))
		{
			::close(fd);
			fail("房主无响应");
			return;
		}
		if(std::string_view{reply} != "ROM OK")
		{
			::close(fd);
			fail(std::string{std::string_view{reply}.substr(0, strnlen(reply, helloReplySize))});
			return;
		}
		if(room.gen.load() != myGen)
		{
			::close(fd);
			return;
		}
		room.joiningRoom.store(false);
		room.connFd.store(fd);
		room.setClientStatus("已连接，你是 2P");
		lanIoLoop(fd, room, false, myGen);
	}};
}

class CustomMainMenuView : public MainMenuView
{
	TextMenuItem joinRoomMain;

public:
	CustomMainMenuView(ViewAttachParams attach): MainMenuView{attach, true}
	{
		joinRoomMain = {"加入房间", attachParams(), [this](Input::Event e){ promptJoinRoom(e); }};
		reloadItems();
	}

	void reloadItems() override
	{
		item.clear();
		loadFileBrowserItems();
		item.emplace_back(&joinRoomMain);
		loadStandardItems();
	}

	void promptJoinRoom(Input::Event e)
	{
		pushAndShowNewCollectValueInputView<const char*>(attachParams(), e, "服务器 IP:端口", "192.168.1.2:7777",
			[this](CollectTextInputView &, auto text)
			{
				std::string_view str{text};
				auto colon = str.rfind(':');
				if(colon == std::string_view::npos)
				{
					app().postMessage("格式为 IP:端口，例如 192.168.1.2:7777");
					return false;
				}
				auto ipStr = std::string{str.substr(0, colon)};
				auto portStr = std::string{str.substr(colon + 1)};
				int port = std::atoi(portStr.c_str());
				if(port <= 0 || port > 65535)
				{
					app().postMessage("端口无效");
					return false;
				}
				lanConnectToRoom(app(), ipStr, (uint16_t)port);
				return true;
			});
	}
};

std::unique_ptr<View> EmuApp::makeCustomView(ViewAttachParams attach, ViewID id)
{
	switch(id)
	{
		case ViewID::MAIN_MENU: return std::make_unique<CustomMainMenuView>(attach);
		case ViewID::SYSTEM_ACTIONS: return std::make_unique<CustomSystemActionsView>(attach);
		case ViewID::VIDEO_OPTIONS: return std::make_unique<CustomVideoOptionView>(attach, videoLayer);
		case ViewID::AUDIO_OPTIONS: return std::make_unique<CustomAudioOptionView>(attach, audio);
		case ViewID::SYSTEM_OPTIONS: return std::make_unique<CustomSystemOptionView>(attach);
		case ViewID::FILE_PATH_OPTIONS: return std::make_unique<CustomFilePathOptionView>(attach);
		default: return nullptr;
	}
}

std::unique_ptr<View> AppMeta::makeEditCheatsView(ViewAttachParams attach, CheatsView& view) { return std::make_unique<EditCheatsView>(attach, view); }
std::unique_ptr<View> AppMeta::makeEditCheatView(ViewAttachParams attach, Cheat& c, BaseEditCheatsView& baseView) { return std::make_unique<EditCheatView>(attach, c, baseView); }

}

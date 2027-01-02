#pragma once

/*  This file is part of EmuFramework.

	Imagine is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 3 of the License, or
	(at your option) any later version.

	Imagine is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with EmuFramework.  If not, see <http://www.gnu.org/licenses/> */

#include <emuframework/defs.hh>
#include <emuframework/EmuTiming.hh>
#include <array>
#include <memory>
#ifndef IG_USE_MODULE_IMAGINE
#include <imagine/gui/View.hh>
#include <imagine/time/Time.hh>
#include <imagine/gfx/GfxText.hh>
#include <imagine/gfx/Quads.hh>
#endif

namespace EmuEx
{

using namespace IG;
class EmuInputView;
class EmuVideoLayer;
class EmuSystem;
struct FrameTimingStats;
struct FrameRateConfig;
struct AudioStats;

struct FrameTimingViewStats
{
	FrameTimingStats stats;
	SteadyClockTimePoint lastFrameTime;
	FrameRate inputRate, outputRate;
};

class EmuView : public View
{
public:
	EmuView(ViewAttachParams, EmuVideoLayer *, EmuSystem &);
	void place() final;
	void prepareDraw() final;
	void draw(Gfx::RendererCommands &__restrict__, ViewDrawParams p = {}) const final;
	void drawStatsText(Gfx::RendererCommands& __restrict__);
	void drawTasOverlay(Gfx::RendererCommands& __restrict__);
	void drawTasInputTable(Gfx::RendererCommands& __restrict__);
	void updateTasInputTable();
	bool hasLayer() const { return layer; }
	void setLayoutInputView(EmuInputView *view) { inputView = view; }
	void setShowFrameTimingStats(bool);
	void setShowAudioStats(bool);
	bool showingFrameTimingStats() const { return showFrameTimingStats; }
	bool showingAudioStats() const { return showAudioStats; }
	void setFrameTimingStats(FrameTimingViewStats);
	void setAudioStats(AudioStats);
	EmuVideoLayer *videoLayer() const { return layer; }
	auto& system(this auto&& self) { return *self.sysPtr; }

private:
	struct StatsDisplay
	{
		Gfx::Text text;
		Gfx::IQuads bgQuads;
		WRect rect{};
	};

	EmuVideoLayer *layer{};
	EmuInputView *inputView{};
	EmuSystem *sysPtr{};
	std::string frameTimingStatsStr;
	std::string audioStatsStr;
	std::string statsStr;
	struct TasOverlayDisplay
	{
		Gfx::Text text;
		Gfx::IQuads bgQuads;
		WRect rect{};
	};

	StatsDisplay statsDisplay;
	TasOverlayDisplay tasOverlayDisplay;
	static constexpr int tasTableRows = 8;
	std::unique_ptr<Gfx::GlyphTextureSet> tasTableFace;
	std::array<std::unique_ptr<Gfx::Text>, 9> tasTableHeaders;
	std::array<std::unique_ptr<Gfx::Text>, tasTableRows> tasTableRowTexts;
	Gfx::IQuads tasTablePanel;
	Gfx::IQuads tasTableHeaderBg;
	Gfx::IQuads tasTableHighlight;
	Gfx::IQuads tasCellBg0, tasCellBg1, tasCellOn0, tasCellOn1;
	WRect tasTableRect{};
	std::array<int, tasTableRows> tasTableLastFrames{};
	int tasTablePad{}, tasTableFrameColW{}, tasTableCellW{}, tasTableRowH{}, tasTableHeaderH{};
	bool showStats{};
	bool showFrameTimingStats{};
	bool showAudioStats{};

	void updateShowStats()
	{
		showStats = showFrameTimingStats || showAudioStats;
		if(!showStats)
		{
			statsStr = {};
			statsDisplay.text.resetString();
		}
	}

	void updateStatsDisplay();
	void placeStats();
};

}

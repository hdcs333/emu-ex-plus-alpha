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

#include <emuframework/EmuView.hh>
#include <emuframework/EmuApp.hh>
#include <emuframework/EmuSystem.hh>
#include <emuframework/EmuAudio.hh>
#include <emuframework/EmuVideoLayer.hh>
#include <emuframework/Option.hh>
import imagine;

namespace EmuEx
{

[[maybe_unused]]
constexpr SystemLogger log{"EmuView"};

EmuView::EmuView(ViewAttachParams attach, EmuVideoLayer *layer, EmuSystem &sys):
	View{attach},
	layer{layer},
	sysPtr{&sys},
	statsDisplay{Gfx::Text{attach.rendererTask, &defaultFace()}, Gfx::IQuads{attach.rendererTask, {.size = 1}}},
	tasOverlayDisplay{Gfx::Text{attach.rendererTask, &defaultFace()}, Gfx::IQuads{attach.rendererTask, {.size = 1}}},
	tasTablePanel{attach.rendererTask, {.size = 1}},
	tasTableHeaderBg{attach.rendererTask, {.size = 1}},
	tasTableHighlight{attach.rendererTask, {.size = 1}},
	tasTableCellQuads{attach.rendererTask, {.size = 256}}
{
	tasOverlayDisplay.text.resetString("正在播放录像");
	auto &app = EmuApp::get(sys.appContext());
	int basePx = defaultFace().metrics().nominalHeight;
	int smallPx = std::max(8, (basePx * 2) / 5);
	tasTableFace = std::make_unique<Gfx::GlyphTextureSet>(renderer(), app.fontManager.makeSystem(), IG::Data::FontSettings{smallPx});
	static constexpr std::array<const char*, 9> headerLabels{"Frame", "A", "B", "S", "T", "U", "D", "L", "R"};
	for(int i = 0; i < 9; i++)
	{
		tasTableHeaders[i] = std::make_unique<Gfx::Text>(attach.rendererTask, tasTableFace.get());
		tasTableHeaders[i]->resetString(headerLabels[i]);
	}
	for(int i = 0; i < tasTableRows; i++)
	{
		tasTableRowTexts[i] = std::make_unique<Gfx::Text>(attach.rendererTask, tasTableFace.get());
		tasTableLastFrames[i] = -9999;
	}
}

void EmuView::prepareDraw()
{
	if(showStats)
	{
		statsDisplay.text.makeGlyphs();
		statsDisplay.text.face()->precacheAlphaNum(renderer());
	}
	tasOverlayDisplay.text.makeGlyphs();
}

void EmuView::draw(Gfx::RendererCommands&__restrict__ cmds, ViewDrawParams) const
{
	using namespace Gfx;
	if(layer && system().isStarted())
	{
		layer->draw(cmds);
	}
}

void EmuView::drawStatsText(Gfx::RendererCommands &__restrict__ cmds)
{
	if(!showStats)
		return;
	if(!statsDisplay.text.isVisible())
		return;
	using namespace Gfx;
	cmds.basicEffect().disableTexture(cmds);
	cmds.basicEffect().setModelView(cmds, Gfx::Mat4::ident());
	cmds.set(BlendMode::ALPHA);
	cmds.setColor({0., 0., 0., .25});
	cmds.drawQuad(statsDisplay.bgQuads, 0);
	cmds.basicEffect().enableAlphaTexture(cmds);
	statsDisplay.text.draw(cmds, statsDisplay.rect.pos(LC2DO) + WPt{statsDisplay.text.spaceWidth(), 0}, LC2DO, ColorName::WHITE);
}

void EmuView::place()
{
	if(layer)
	{
		layer->place(viewRect(), displayRect(), inputView, system());
		auto cr = layer->contentRect();
		if(cr.xSize() > 0 && cr.ySize() > 0)
		{
			tasOverlayDisplay.text.resetString("正在播放录像");
			tasOverlayDisplay.text.makeGlyphs();
			tasOverlayDisplay.text.compile();
			auto textSize = tasOverlayDisplay.text.pixelSize();
			int sp = std::max(2, int(tasOverlayDisplay.text.spaceWidth()));
			int margin = std::max(2, int(std::min(cr.xSize(), cr.ySize()) / 64));
			WRect rect{{}, {int(textSize.x) + sp * 2, int(tasOverlayDisplay.text.fullHeight()) + sp}};
			rect.setPos(WPt{cr.x + margin, cr.y2 - margin}, LB2DO);
			tasOverlayDisplay.rect = rect;
			tasOverlayDisplay.bgQuads.write(0, {.bounds = rect.as<int16_t>()});
		}
	}
	// 计算左侧输入表尺寸/位置
	for(int i = 0; i < 9; i++)
	{
		tasTableHeaders[i]->makeGlyphs();
		tasTableHeaders[i]->compile();
	}
	// 预先缓存数字字形，之后每帧更新行号时不再创建字形
	tasTableRowTexts[0]->resetString("0123456789");
	tasTableRowTexts[0]->makeGlyphs();
	tasTableRowTexts[0]->compile();
	tasTableRowTexts[0]->resetString("000000");
	tasTableRowTexts[0]->makeGlyphs();
	tasTableRowTexts[0]->compile();
	int numW = tasTableRowTexts[0]->width();
	tasTableRowTexts[0]->resetString();
	for(int i = 0; i < tasTableRows; i++)
		tasTableLastFrames[i] = -9999;
	int sp = std::max(2, int(tasTableHeaders[1]->spaceWidth()));
	int glyphH = std::max(tasTableHeaders[0]->fullHeight(), tasTableHeaders[1]->fullHeight());
	tasTablePad = sp;
	tasTableFrameColW = std::max(tasTableHeaders[0]->width(), numW) + sp * 2;
	tasTableCellW = 0;
	for(int i = 1; i < 9; i++)
		tasTableCellW = std::max(tasTableCellW, tasTableHeaders[i]->width());
	tasTableCellW += sp * 2;
	tasTableHeaderH = glyphH + sp;
	tasTableRowH = glyphH + std::max(2, sp / 2);
	int tableW = tasTablePad + tasTableFrameColW + tasTableCellW * 8 + tasTablePad;
	int tableH = tasTablePad + tasTableHeaderH + tasTableRowH * tasTableRows + tasTablePad;
	auto v = viewRect();
	int margin = std::max(4, int(v.xSize() * 0.015f));
	int x = v.x + margin;
	int y = v.y + std::max(margin, (v.ySize() - tableH) / 2);
	tasTableRect = {{x, y}, {x + tableW, y + tableH}};
	placeStats();
}

void EmuView::updateTasInputTable()
{
	auto &app = EmuApp::get(system().appContext());
	if(!app.tasInputTableVisible.load())
		return;
	int rowStart = app.tasInputRowStart;
	int frameCount = app.tasInputFrameCount;
	for(int i = 0; i < tasTableRows; i++)
	{
		int frame = rowStart + i;
		if(frame < 0 || frame >= frameCount)
		{
			if(tasTableLastFrames[i] != -1)
			{
				tasTableRowTexts[i]->resetString();
				tasTableLastFrames[i] = -1;
			}
			continue;
		}
		if(tasTableLastFrames[i] != frame)
		{
			tasTableRowTexts[i]->resetString(std::format("{}", frame));
			tasTableRowTexts[i]->compile();
			tasTableLastFrames[i] = frame;
		}
	}
}

void EmuView::drawTasInputTable(Gfx::RendererCommands &__restrict__ cmds)
{
	auto &app = EmuApp::get(system().appContext());
	if(!app.tasInputTableVisible.load())
		return;
	if(tasTableRect.size().x <= 0 || tasTableRect.size().y <= 0)
		return;
	using namespace Gfx;
	int x0 = tasTableRect.x + tasTablePad;
	int y0 = tasTableRect.y + tasTablePad;
	int rowsY0 = y0 + tasTableHeaderH;
	int rowStart = app.tasInputRowStart;
	int frameCount = app.tasInputFrameCount;
	int curFrame = app.tasInputCurrentFrame;
	int curRow = (curFrame >= rowStart) ? curFrame - rowStart : -1;
	int cellGap = std::max(1, tasTablePad / 3);
	auto &basic = cmds.basicEffect();
	basic.disableTexture(cmds);
	basic.setModelView(cmds, Gfx::Mat4::ident());
	cmds.set(BlendMode::ALPHA);
	tasTablePanel.write(0, {.bounds = tasTableRect.as<int16_t>()});
	cmds.setColor(Color{0.f, 0.f, 0.f, .55f});
	cmds.drawQuad(tasTablePanel, 0);
	WRect headerBg{{tasTableRect.x, tasTableRect.y}, {tasTableRect.x2, tasTableRect.y + tasTablePad + tasTableHeaderH}};
	tasTableHeaderBg.write(0, {.bounds = headerBg.as<int16_t>()});
	cmds.setColor(Color{.35f, .35f, .35f, .35f});
	cmds.drawQuad(tasTableHeaderBg, 0);
	if(curRow >= 0 && curRow < tasTableRows)
	{
		int ry = rowsY0 + curRow * tasTableRowH;
		WRect hl{{x0, ry}, {x0 + tasTableFrameColW + 8 * tasTableCellW, ry + tasTableRowH}};
		tasTableHighlight.write(0, {.bounds = hl.as<int16_t>()});
		cmds.setColor(Color{.25f, .5f, .95f, .40f});
		cmds.drawQuad(tasTableHighlight, 0);
	}
	int idx = 0;
	for(int pass = 0; pass < 2; pass++)
	{
		if(pass == 1)
		{
			int bgCount = idx;
			for(int i = 0; i < tasTableRows; i++)
			{
				int frame = rowStart + i;
				if(frame < 0 || frame >= frameCount)
					continue;
				int y = rowsY0 + i * tasTableRowH;
				uint8_t bits = app.tasInputButtons[i];
				for(int c = 0; c < 8; c++)
				{
					if(!(bits & (1u << c)))
						continue;
					int cx = x0 + tasTableFrameColW + c * tasTableCellW + cellGap;
					int cy = y + cellGap;
					WRect cell{{cx, cy}, {cx + tasTableCellW - cellGap * 2, cy + tasTableRowH - cellGap * 2}};
					if(idx < 256)
						Gfx::IQuad({.bounds = cell.as<int16_t>()}).write(tasTableCellQuads, idx++);
				}
			}
			int onCount = idx - bgCount;
			if(bgCount)
			{
				cmds.setColor(Color{1.f, 1.f, 1.f, .16f});
				cmds.drawQuads(tasTableCellQuads, 0, bgCount);
			}
			if(onCount)
			{
				cmds.setColor(Color{.3f, .65f, 1.f, .90f});
				cmds.drawQuads(tasTableCellQuads, bgCount, onCount);
			}
		}
		else
		{
			for(int i = 0; i < tasTableRows; i++)
			{
				int frame = rowStart + i;
				if(frame < 0 || frame >= frameCount)
					continue;
				int y = rowsY0 + i * tasTableRowH;
				uint8_t bits = app.tasInputButtons[i];
				for(int c = 0; c < 8; c++)
				{
					if(bits & (1u << c))
						continue;
					int cx = x0 + tasTableFrameColW + c * tasTableCellW + cellGap;
					int cy = y + cellGap;
					WRect cell{{cx, cy}, {cx + tasTableCellW - cellGap * 2, cy + tasTableRowH - cellGap * 2}};
					if(idx < 256)
						Gfx::IQuad({.bounds = cell.as<int16_t>()}).write(tasTableCellQuads, idx++);
				}
			}
		}
	}
	basic.enableAlphaTexture(cmds);
	int headerCenterY = y0 + tasTableHeaderH / 2;
	for(int h = 0; h < 9; h++)
	{
		auto &t = *tasTableHeaders[h];
		int cx = (h == 0) ? x0 : x0 + tasTableFrameColW + (h - 1) * tasTableCellW;
		int cw = (h == 0) ? tasTableFrameColW : tasTableCellW;
		int tx = cx + (cw - t.width()) / 2;
		t.draw(cmds, {tx, headerCenterY}, LC2DO, ColorName::WHITE);
	}
	for(int i = 0; i < tasTableRows; i++)
	{
		int frame = rowStart + i;
		if(frame < 0 || frame >= frameCount)
			continue;
		auto &t = *tasTableRowTexts[i];
		int tx = x0 + (tasTableFrameColW - t.width()) / 2;
		int ty = rowsY0 + i * tasTableRowH + tasTableRowH / 2;
		t.draw(cmds, {tx, ty}, LC2DO, frame == curFrame ? Color{.55f, .85f, 1.f, 1.f} : Color{1.f, 1.f, 1.f, 1.f});
	}
}

void EmuView::drawTasOverlay(Gfx::RendererCommands &__restrict__ cmds)
{
	auto &app = EmuApp::get(system().appContext());
	if(!app.tasMoviePlayingLabel.load())
		return;
	if(!tasOverlayDisplay.text.isVisible())
		return;
	using namespace Gfx;
	cmds.basicEffect().disableTexture(cmds);
	cmds.basicEffect().setModelView(cmds, Gfx::Mat4::ident());
	cmds.set(BlendMode::ALPHA);
	cmds.setColor({0., 0., 0., .55});
	cmds.drawQuad(tasOverlayDisplay.bgQuads, 0);
	cmds.basicEffect().enableAlphaTexture(cmds);
	auto &r = tasOverlayDisplay.rect;
	int sp = std::max(2, int(tasOverlayDisplay.text.spaceWidth()));
	tasOverlayDisplay.text.draw(cmds, r.pos(LC2DO) + WPt{sp, 0}, LC2DO, ColorName::WHITE);
}

void EmuView::updateStatsDisplay()
{
	statsStr.clear();
	if(showFrameTimingStats)
		statsStr += frameTimingStatsStr;
	if(showAudioStats)
	{
		if(statsStr.size())
			statsStr += "\n\n";
		statsStr += audioStatsStr;
	}
	statsDisplay.text.resetString(statsStr);
}

void EmuView::placeStats()
{
	if(!showStats)
		return;
	if(statsDisplay.text.compile())
	{
		WRect rect = {{},
			{statsDisplay.text.pixelSize().x + statsDisplay.text.spaceWidth() * 2, statsDisplay.text.fullHeight()}};
		rect.setPos(viewRect().pos(LC2DO), LC2DO);
		statsDisplay.rect = rect;
		statsDisplay.bgQuads.write(0, {.bounds = rect.as<int16_t>()});
	}
}

void EmuView::setShowFrameTimingStats(bool on)
{
	showFrameTimingStats = on;
	updateShowStats();
}

void EmuView::setShowAudioStats(bool on)
{
	showFrameTimingStats = on;
	updateShowStats();
}

void EmuView::setFrameTimingStats(FrameTimingViewStats viewStats)
{
	if(!showFrameTimingStats)
		return;
	const Screen& emuScreen = *screen();
	auto& stats = viewStats.stats;
	SteadyClockDuration deltaDuration{};
	Milliseconds deltaDurationMS{};
	if(hasTime(viewStats.lastFrameTime))
	{
		deltaDuration = stats.startOfFrame - viewStats.lastFrameTime;
		deltaDurationMS = duration_cast<Milliseconds>(stats.startOfFrame - viewStats.lastFrameTime);
	}
	auto frameDuration = duration_cast<Milliseconds>(stats.endOfFrame - stats.startOfFrame);
	auto clockHz = emuScreen.frameTimerRate().hz();
	frameTimingStatsStr.clear();
	std::format_to(std::back_inserter(frameTimingStatsStr), "Frame Timing Stats\n\n"
		"Screen: {:g}Hz\n"
		"Clock: {:g}Hz\n"
		"Input: {:g}Hz\n"
		"Output: {:g}Hz\n"
		"Delta Time: {} ({:.2f}Hz)\n"
		"Frame Time: {}",
		emuScreen.frameRate().hz(), clockHz,
		viewStats.inputRate.hz(), viewStats.outputRate.hz(),
		deltaDurationMS, toHz(deltaDuration), frameDuration);
	if(enableFullFrameTimingStats)
	{
		auto callbackOverhead = duration_cast<Milliseconds>(stats.startOfEmulation - stats.startOfFrame);
		auto emulationTime = duration_cast<Milliseconds>(stats.waitForPresent - stats.startOfEmulation);
		auto presentTime = duration_cast<Milliseconds>(stats.endOfFrame - SteadyClockTimePoint{stats.waitForPresent});
		frameTimingStatsStr += std::format("\nCallback/Emulate/Present: {} {} {}\n"
			"Missed Frames: {}",
			callbackOverhead, emulationTime, presentTime, int(stats.missedFrameCallbacks));
	}
	updateStatsDisplay();
	placeStats();
}

void EmuView::setAudioStats(AudioStats stats)
{
	if(!showAudioStats)
		return;
	audioStatsStr.clear();
	std::format_to(std::back_inserter(audioStatsStr), "Audio Stats\n\n"
		"Underruns:{}\n"
		"Overruns:{}\n"
		"Callbacks per second:{}\n"
		"Frames per callback:{:g}\n"
		"Total frames:{}",
		stats.underruns, stats.overruns, stats.callbacks, stats.avgCallbackFrames, stats.frames);
	updateStatsDisplay();
	placeStats();
}

}

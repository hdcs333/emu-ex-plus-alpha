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
	tasOverlayDisplay{Gfx::Text{attach.rendererTask, &defaultFace()}, Gfx::IQuads{attach.rendererTask, {.size = 1}}}
{
	tasOverlayDisplay.text.resetString("正在播放录像");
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
	placeStats();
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

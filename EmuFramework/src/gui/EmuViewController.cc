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

#include <emuframework/EmuViewController.hh>
#include <emuframework/EmuApp.hh>
#include <emuframework/AppKeyCode.hh>
#include <emuframework/VController.hh>
#include <imagine/input/TextField.hh>
#include <emuframework/MainMenuView.hh>
#include "../WindowData.hh"
#include <fstream>
import imagine;

namespace EmuEx
{

using namespace IG;

constexpr SystemLogger log{"EmuViewController"};

// 临时调试日志：写到 sdcard 上，方便手机端直接读（logcat 拿不到）
static void chatDbg(const char *msg)
{
	std::ofstream f{"/sdcard/Exagear/nes.emu/chat_debug.log", std::ios::app};
	if(f)
		f << msg << "\n";
}

EmuViewController::EmuViewController(ViewAttachParams viewAttach,
	VController &vCtrl, EmuVideoLayer &videoLayer, EmuSystem &sys):
	emuView{viewAttach, &videoLayer, sys},
	inputView{viewAttach, vCtrl, videoLayer},
	popup{viewAttach},
	viewStack{viewAttach, app()},
	chatLogText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatSendText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatInputText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatPendingText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatCloseText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatBgQuad{viewAttach.rendererTask, {.size = 1}},
	chatBtnText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatBtnBg{viewAttach.rendererTask, {.size = 1}}
{
	inputView.setController(this);
	auto &face = viewAttach.viewManager.defaultFace;
	{
		auto viewNav = std::make_unique<BasicNavView>
		(
			viewAttach,
			&face,
			app().asset(AssetID::arrow),
			app().asset(AssetID::display)
		);
		viewNav->setRotateLeftButton(true);
		viewNav->setOnPushLeftBtn(
			[this](const Input::Event &)
			{
				viewStack.popAndShow();
			});
		viewNav->setOnPushRightBtn(
			[this](const Input::Event &)
			{
				app().showEmulation();
			});
		viewNav->showRightBtn(false);
		viewStack.setShowNavViewBackButton(viewAttach.viewManager.needsBackControl);
		AppMeta::onCustomizeNavView(*viewNav);
		viewStack.setNavView(std::move(viewNav));
	}
	viewStack.showNavView(app().showsTitleBar);
	emuView.setLayoutInputView(&inputView);
}

static bool shouldExitFromViewRootWithoutPrompt(const Input::KeyEvent &e)
{
	return e.map() == Input::Map::SYSTEM && (Config::envIsAndroid || Config::envIsLinux);
}

EmuMenuViewStack::EmuMenuViewStack(ViewAttachParams attach, EmuApp &app):
	ViewStack(attach), emuAppPtr{&app} {}

bool EmuMenuViewStack::inputEvent(const Input::Event& e)
{
	if(ViewStack::inputEvent(e))
	{
		return true;
	}
	if(e.keyEvent())
	{
		auto &keyEv = *e.keyEvent();
		bool hasEmuContent = app().system().hasContent();
		if(keyEv.pushed(Input::DefaultKey::CANCEL))
		{
			if(size() == 1)
			{
				//log.info("cancel button at view stack root");
				if(keyEv.repeated())
				{
					return true;
				}
				if(hasEmuContent || (!hasEmuContent && !shouldExitFromViewRootWithoutPrompt(keyEv)))
				{
					app().showExitAlert(top().attachParams(), e);
				}
				else
				{
					app().appContext().exit();
				}
			}
			else
			{
				popAndShow();
			}
			return true;
		}
		if(keyEv.pushed() && app().viewController().isMenuDismissKey(keyEv) && !hasModalView())
		{
			app().showEmulation();
			return true;
		}
	}
	return false;
}

void EmuViewController::pushAndShow(std::unique_ptr<View> v, const Input::Event &e, bool needsNavView, bool isModal)
{
	app().showUI(false);
	viewStack.pushAndShow(std::move(v), e, needsNavView, isModal);
}

void EmuViewController::pop()
{
	viewStack.pop();
	uiOverEmu = viewStack.hasModalView();
}

void EmuViewController::popTo(View &v)
{
	viewStack.popTo(v);
}

void EmuViewController::dismissView(View &v, bool refreshLayout)
{
	viewStack.dismissView(v, showingEmulation ? false : refreshLayout);
}

void EmuViewController::dismissView(int idx, bool refreshLayout)
{
	viewStack.dismissView(idx, showingEmulation ? false : refreshLayout);
}

bool EmuViewController::inputEvent(const Input::Event& e)
{
	if(showingEmulation)
	{
		if(chatVisible)
		{
			// 面板打开时按返回/菜单键也关掉，避免被面板吞掉输入后“卡住”
			if(auto *keyEv = e.keyEvent(); keyEv && keyEv->pushed() && isMenuDismissKey(*keyEv))
			{
				toggleChatOverlay();
				return true;
			}
		}
		if(auto *motionEv = e.motionEvent(); motionEv && motionEv->isPointer())
		{
			auto pos = motionEv->pos();
			if(chatBtnRect.overlaps(pos))
			{
				if(motionEv->state() == Input::Action::PUSHED)
				{
					chatDbg("tap on chat button");
					toggleChatOverlay();
				}
				return true;
			}
			if(chatVisible)
			{
				chatInputEvent(e);
				return true; // 面板打开时不让触摸漏到虚拟手柄
			}
		}
		if(uiOverEmu && viewStack.hasModalView() && viewStack.inputEvent(e))
			return true;
		return inputView.inputEvent(e);
	}
	return viewStack.inputEvent(e);
}

bool EmuViewController::extraWindowInputEvent(const Input::Event &e)
{
	if(showingEmulation && e.keyEvent())
	{
		if(uiOverEmu && viewStack.hasModalView() && viewStack.inputEvent(e))
			return true;
		return inputView.inputEvent(e);
	}
	return false;
}

void EmuViewController::movePopupToWindow(Window &win)
{
	auto &origWin = popup.window();
	if(origWin == win)
		return;
	auto &origWinData = windowData(origWin);
	origWinData.hasPopup = false;
	auto &winData = windowData(win);
	winData.hasPopup = true;
	popup.setWindow(&win);
}

void EmuViewController::moveEmuViewToWindow(Window &win)
{
	auto &origWin = emuView.window();
	if(origWin == win)
		return;
	if(showingEmulation)
	{
		win.setDrawEventEnabled(origWin.setDrawEventEnabled(true));
	}
	auto &origWinData = windowData(origWin);
	origWinData.hasEmuView = false;
	auto &winData = windowData(win);
	winData.hasEmuView = true;
	emuView.setWindow(&win);
	winData.applyViewRect(emuView);
	if(win == appContext().mainWindow())
		emuView.setLayoutInputView(&inputView);
	else
		emuView.setLayoutInputView(nullptr);
}

void EmuViewController::configureWindowForEmulation(Window& win, bool running)
{
	emuView.renderer().setWindowValidOrientations(win, running ? app().emuOrientation.value() : app().menuOrientation.value());
	emuView.renderer().task().setPresentMode(win, running ? Gfx::PresentMode(app().effectivePresentMode()) : Gfx::PresentMode::Auto);
	movePopupToWindow(running ? emuView.window() : inputView.window());
}

void EmuViewController::showEmulationView()
{
	if(showingEmulation)
		return;
	viewStack.top().onHide();
	showingEmulation = true;
	emuView.window().configureFrameClock(app().frameClockSource, FrameClockUsage::fixedRate);
	configureWindowForEmulation(emuView.window(), true);
	if(emuView.window() != inputView.window())
		inputView.postDraw();
	inputView.resetInput();
	placeEmuViews();
	inputView.setSystemGestureExclusion(true);
}

void EmuViewController::showMenuView(bool updateTopView)
{
	if(!showingEmulation)
		return;
	showingEmulation = false;
	emuView.window().configureFrameClock();
	inputView.setSystemGestureExclusion(false);
	configureWindowForEmulation(emuView.window(), false);
	emuView.postDraw();
	if(updateTopView)
	{
		viewStack.show();
		viewStack.top().postDraw();
	}
}

void EmuViewController::placeEmuViews()
{
	emuView.place();
	inputView.place();
	placeChatButton();
	if(chatVisible)
		placeChatPanel();
}

void EmuViewController::placeElements()
{
	//log.info("placing app elements");
	{
		auto &winData = windowData(popup.window());
		winData.applyViewRect(popup);
		popup.place();
	}
	auto &winData = app().mainWindowData();
	emuView.manager().setTableXIndentToDefault(appContext().mainWindow());
	placeEmuViews();
	WRect contentBounds = winData.contentBounds();
	WRect windowBounds = winData.windowBounds();
	if(app().menuScale != 100)
	{
		float scaler = app().menuScale / 100.f;
		contentBounds *= scaler;
		contentBounds.setPos(winData.contentBounds().pos(C2DO), C2DO);
		windowBounds = contentBounds;
	}
	viewStack.place(contentBounds, windowBounds);
}

void EmuViewController::updateMainWindowViewport(Window &win, Viewport viewport, Gfx::RendererTask &task)
{
	auto &winData = windowData(win);
	task.setDefaultViewport(win, viewport);
	winData.updateWindowViewport(win, viewport, task.renderer());
	if(winData.hasEmuView)
	{
		winData.applyViewRect(emuView);
	}
	winData.applyViewRect(inputView);
	placeElements();
}

void EmuViewController::updateExtraWindowViewport(Window &win, Viewport viewport, Gfx::RendererTask &task)
{
	log.info("view resize for extra window");
	task.setDefaultViewport(win, viewport);
	auto &winData = windowData(win);
	winData.updateWindowViewport(win, viewport, task.renderer());
	winData.applyViewRect(emuView);
	emuView.place();
}

void EmuViewController::popToSystemActionsMenu()
{
	viewStack.popTo(viewStack.viewIdx("System Actions"));
}

void EmuViewController::postDrawToEmuWindows()
{
	emuView.window().postDraw();
}

Screen *EmuViewController::emuWindowScreen() const
{
	return emuView.window().screen();
}

Window &EmuViewController::emuWindow() const
{
	return emuView.window();
}

WindowData &EmuViewController::emuWindowData()
{
	return windowData(emuView.window());
}

void EmuViewController::pushAndShowModal(std::unique_ptr<View> v, const Input::Event &e, bool needsNavView)
{
	pushAndShow(std::move(v), e, needsNavView, true);
}

void EmuViewController::pushAndShowModal(std::unique_ptr<View> v, bool needsNavView)
{
	auto e = v->appContext().defaultInputEvent();
	pushAndShowModal(std::move(v), e, needsNavView);
}

bool EmuViewController::hasModalView() const
{
	return viewStack.hasModalView();
}

void EmuViewController::popModalViews()
{
	viewStack.popModalViews();
}

void EmuViewController::prepareDraw()
{
	popup.prepareDraw();
	chatBtnText.resetString("C");
	chatBtnText.makeGlyphs();
	chatBtnText.compile();
	chatBtnText.face()->precacheAlphaNum(emuView.renderer());
	if(chatVisible)
	{
		chatDbg("prepareDraw: chat visible");
		if(chatNeedsPrepare)
			prepareChatOverlay();
		updateChatOverlayTexts();
	}
	emuView.prepareDraw();
	viewStack.prepareDraw();
}

static Gfx::DrawAsyncMode drawAsyncMode(bool showingEmulation)
{
	return showingEmulation ? Gfx::DrawAsyncMode::FULL : Gfx::DrawAsyncMode::AUTO;
}

bool EmuViewController::drawMainWindow(Window &win, WindowDrawParams params, Gfx::RendererTask &task)
{
	// 游戏画面路径下没人调用 prepareDraw()，字形/排版/纹理会被漏掉（表现就是只有背景灰框）。
	// 这里在真正绘制之前补上（与 prepareDraw 同一线程、同一时机）。
	if(showingEmulation)
	{
		if(chatVisible)
		{
			if(chatNeedsPrepare)
				prepareChatOverlay();
			updateChatOverlayTexts();
		}
		else if(uiOverEmu && viewStack.hasModalView())
			viewStack.prepareDraw();
	}
	return task.draw(win, params, {.asyncMode = drawAsyncMode(app().systemTask.waitingForPresent())},
		[this, isBlankFrame = std::exchange(drawBlankFrame, {})](Window &win, Gfx::RendererCommands &cmds)
	{
		auto &winData = windowData(win);
		cmds.basicEffect().setModelViewProjection(cmds, Gfx::Mat4::ident(), winData.projM);
		if(showingEmulation)
		{
			if(winData.hasEmuView && !isBlankFrame)
			{
				emuView.draw(cmds);
			}
			inputView.draw(cmds);
			if(uiOverEmu && viewStack.hasModalView())
				viewStack.draw(cmds);
			if(onChatPump)
			{
				// 主线程取网络线程收到的聊天消息（每帧最多 8 条）
				std::string msg;
				for(int i = 0; i < 8 && onChatPump(msg); i++)
					pushChatMessage(msg);
			}
			drawChatButton(cmds);
			drawChatOverlay(cmds);
			emuView.drawStatsText(cmds);
			if(winData.hasPopup)
				popup.draw(cmds);
			cmds.present(std::exchange(presentTime, {}));
			app().systemTask.notifyWindowPresented();
		}
		else
		{
			if(winData.hasEmuView)
			{
				emuView.draw(cmds);
			}
			viewStack.draw(cmds);
			popup.draw(cmds);
			cmds.present();
		}
		cmds.clear();
	});
}

bool EmuViewController::drawExtraWindow(Window &win, WindowDrawParams params, Gfx::RendererTask &task)
{
	return task.draw(win, params, {.asyncMode = drawAsyncMode(showingEmulation)},
		[this](Window &win, Gfx::RendererCommands &cmds)
	{
		auto &winData = windowData(win);
		cmds.basicEffect().setModelViewProjection(cmds, Gfx::Mat4::ident(), winData.projM);
		emuView.draw(cmds);
		if(winData.hasPopup)
		{
			popup.draw(cmds);
		}
		cmds.present(std::exchange(presentTime, {}));
		app().systemTask.notifyWindowPresented();
		cmds.clear();
	});
}

void EmuViewController::popToRoot()
{
	viewStack.popToRoot();
}

void EmuViewController::showNavView(bool show)
{
	viewStack.showNavView(show);
}

void EmuViewController::setShowNavViewBackButton(bool show)
{
	viewStack.setShowNavViewBackButton(show);
}

void EmuViewController::showSystemActionsView(ViewAttachParams attach, const Input::Event &e)
{
	app().showUI();
	if(!viewStack.contains("System Actions"))
	{
		viewStack.pushAndShow(app().makeView(attach, EmuApp::ViewID::SYSTEM_ACTIONS), e);
	}
}

void EmuViewController::onInputDevicesChanged()
{
	if(viewStack.size() == 1) // update bluetooth items
		viewStack.top().onShow();
}

void EmuViewController::onSystemCreated()
{
	viewStack.navView()->showRightBtn(true);
}

void EmuViewController::onSystemClosed()
{
	viewStack.navView()->showRightBtn(false);
	if(int idx = viewStack.viewIdx("System Actions");
		idx > 0)
	{
		// pop to menu below System Actions
		viewStack.popTo(idx - 1);
	}
}

MainMenuView &EmuViewController::mainMenu()
{
	return static_cast<MainMenuView&>(viewStack.viewAtIdx(0));
}

EmuVideoLayer &EmuViewController::videoLayer() const
{
	return *emuView.videoLayer();
}

ApplicationContext EmuViewController::appContext() const
{
	return emuWindow().appContext();
}

bool EmuViewController::isMenuDismissKey(const Input::KeyEvent &e) const
{
	using namespace Input;
	std::array dismissKeys{Keycode::MENU, Keycode::GAME_Y, Keycode::GAME_MODE};
	if(Config::MACHINE_IS_PANDORA && e.device()->subtype() == Device::Subtype::PANDORA_HANDHELD)
	{
		if(hasModalView()) // make sure not performing text input
			return false;
		dismissKeys[0] = Keycode::SPACE;
	}
	return std::ranges::any_of(dismissKeys, [&](auto &k){return e.key() == k;});
}

void EmuViewController::onHide()
{
	viewStack.top().onHide();
}

// ===================== 游戏内聊天面板（不暂停游戏） =====================

void EmuViewController::toggleChatOverlay()
{
	chatDbg("toggleChatOverlay enter");
	chatVisible = !chatVisible;
	if(chatVisible)
	{
		// 只设标记：字形/排版/上传纹理全部放到渲染线程里做，
		// 在触摸事件线程里 compile 会等 GPU 而卡死
		chatNeedsPrepare = true;
		chatLogDirty = true;
		chatInputDirty = true;
		chatInputShown.clear();
		chatPendingFrames = 0;
		placeChatPanel(); // 纯坐标计算，顺手算好
		// 聊天时不要因为键盘/失焦暂停游戏，退出时还原
		savedPauseUnfocused = app().pauseUnfocused;
		savedPauseForViews = app().pauseForViews;
		app().pauseUnfocused = false;
		app().pauseForViews = false;
	}
	else
	{
		app().pauseUnfocused = savedPauseUnfocused;
		app().pauseForViews = savedPauseForViews;
		if(chatField)
		{
			chatField->cancel();
			chatField.reset();
		}
	}
	chatDbg(chatVisible ? "toggleChatOverlay -> visible" : "toggleChatOverlay -> hidden");
	emuView.postDraw();
}

void EmuViewController::pushChatMessage(std::string_view str)
{
	chatMsgs[chatMsgNext % chatMsgs.size()] = std::string{str};
	chatMsgNext++;
	if(chatVisible)
	{
		chatScroll = 0; // 新消息自动回到底部
		chatLogDirty = true;
		emuView.postDraw();
	}
}

void EmuViewController::updateChatLogText()
{
	auto lineH = std::max<int>(1, chatLogText.face()->nominalHeight());
	int lines = std::max<int>(2, int(chatLogRect.size().y) / lineH);
	unsigned total = chatMsgNext < chatMsgs.size() ? chatMsgNext : (unsigned)chatMsgs.size();
	unsigned skip = std::min<unsigned>((unsigned)std::max(0, chatScroll), total);
	unsigned end = total - skip;
	unsigned start = end > (unsigned)lines ? end - (unsigned)lines : 0;
	std::string str;
	for(unsigned i = start; i < end; i++)
	{
		unsigned idx = (chatMsgNext - total + i) % chatMsgs.size();
		if(chatMsgs[idx].empty())
			continue;
		str += chatMsgs[idx];
		if(str.size() && str.back() != '\n')
			str += '\n';
	}
	if(str.empty())
		str = "(no messages)";
	chatLogText.resetString(str);
	chatLogText.makeGlyphs();
	chatLogText.compile({.maxLineSize = std::max(1, int(chatLogRect.size().x) - chatPadW * 2)});
}

void EmuViewController::placeChatPanel()
{
	// multiness 风格的小面板：居中，紫色描边，上输入、中消息、下 pending + SEND
	auto vr = emuView.viewRect();
	int W = int(vr.size().x), H = int(vr.size().y);
	if(W <= 0 || H <= 0)
		return;
	int lineH = std::max<int>(1, chatLogText.face()->nominalHeight());
	chatBorderW = std::max(3, lineH / 7);
	chatPadW = std::max(4, lineH / 3);
	int pw = std::min(std::max(W * 52 / 100, lineH * 10), W - 8);
	int ph = std::min(std::max(H * 38 / 100, lineH * 7), H - 8);
	int px = int(vr.x) + (W - pw) / 2;
	int py = int(vr.y) + (H - ph) / 2;
	chatPanelRect = {{px, py}, {pw, ph}};
	int ix = px + chatBorderW + chatPadW;
	int iy = py + chatBorderW + chatPadW;
	int iw = pw - (chatBorderW + chatPadW) * 2;
	int inH = lineH * 2;
	int sendH = lineH * 2;
	int sendW = std::max(pw * 24 / 100, lineH * 4);
	chatInputRect = {{ix, iy}, {iw, inH}};
	int sendX = px + pw - chatBorderW - chatPadW - sendW;
	int sendY = py + ph - chatBorderW - chatPadW - sendH;
	chatSendRect = {{sendX, sendY}, {sendW, sendH}};
	chatPendingRect = {{ix, sendY - chatPadW - lineH}, {iw, lineH}};
	int logTop = iy + inH + chatPadW;
	int logH = std::max(lineH, chatPendingRect.y - chatPadW - logTop);
	chatLogRect = {{ix, logTop}, {iw, logH}};
	int closeW = lineH * 3 / 2;
	chatCloseRect = {{px + pw - chatBorderW - closeW, py + chatBorderW}, {closeW, closeW}};
}


void EmuViewController::drawChatOverlay(Gfx::RendererCommands &__restrict__ cmds)
{
	if(!chatVisible)
		return;
	using namespace Gfx;
	cmds.set(BlendMode::ALPHA);
	cmds.basicEffect().disableTexture(cmds);
	auto fillRect = [&](WRect r, Color4F c)
	{
		chatBgQuad.write(0, {.bounds = r.as<int16_t>()});
		cmds.setColor(c);
		cmds.drawQuad(chatBgQuad, 0);
	};
	// 紫色外框 + 深色内底
	fillRect(chatPanelRect, Color4F{.24f, .16f, .55f, 1.f});
	WRect inner{{chatPanelRect.x + chatBorderW, chatPanelRect.y + chatBorderW},
		{chatPanelRect.size().x - chatBorderW * 2, chatPanelRect.size().y - chatBorderW * 2}};
	fillRect(inner, Color4F{.05f, .05f, .05f, .92f});
	// 输入框（白）与发送按钮（浅灰）
	fillRect(chatInputRect, Color4F{.94f, .94f, .94f, 1.f});
	fillRect(chatSendRect, Color4F{.72f, .72f, .72f, 1.f});
	cmds.basicEffect().enableAlphaTexture(cmds);

	if(chatInputText.isVisible())
	{
		Color4F inputColor = chatDraft.empty() ? Color4F{.45f, .45f, .45f, 1.f} : Color4F(ColorName::BLACK);
		chatInputText.draw(cmds, {chatInputRect.x + chatPadW, chatInputRect.y + int(chatInputRect.size().y) / 2}, LC2DO, inputColor);
	}
	if(chatLogText.isVisible())
		chatLogText.draw(cmds, {chatLogRect.x + chatPadW, chatLogRect.y + chatLogText.fullHeight() / 2}, LC2DO, ColorName::WHITE);
	// pending 状态（发送后短暂显示，模仿 multiness）
	if(chatPendingFrames > 0)
	{
		chatPendingFrames--;
		if(chatPendingText.isVisible())
			chatPendingText.draw(cmds, {chatPendingRect.x + int(chatPendingRect.size().x) - chatPadW - chatPendingText.pixelSize().x,
				chatPendingRect.y + chatPendingRect.size().y / 2}, LC2DO, Color4F{.70f, .70f, .70f, 1.f});
	}
	if(chatSendText.isVisible())
		chatSendText.draw(cmds, {chatSendRect.x + (int(chatSendRect.size().x) - int(chatSendText.pixelSize().x)) / 2,
			chatSendRect.y + int(chatSendRect.size().y) / 2}, LC2DO, ColorName::BLACK);
	if(chatCloseText.isVisible())
		chatCloseText.draw(cmds, {chatCloseRect.x + (int(chatCloseRect.size().x) - int(chatCloseText.pixelSize().x)) / 2,
			chatCloseRect.y + int(chatCloseRect.size().y) / 2}, LC2DO, Color4F{.75f, .75f, .75f, 1.f});
}


void EmuViewController::openChatInputField()
{
	if(chatField)
	{
		chatField->place(chatInputRect);
		return;
	}
	chatField = std::make_unique<Input::TextField>(appContext(),
		[this](const char *str)
		{
			if(!str)
				return;
			chatDraft = str;
			chatInputDirty = true;
		},
		chatDraft.c_str(), "Message",
		chatLogText.face()->fontSettings().pixelHeight());
	chatField->place(chatInputRect);
}

void EmuViewController::prepareChatOverlay()
{
	chatDbg("prepareChatOverlay");
	// 排版只做纯数学；字形/纹理在渲染线程里生成
	placeChatPanel();
	auto prep = [&](Gfx::Text &t, std::string_view s)
	{
		t.resetString(s);
		t.makeGlyphs();
		t.compile();
	};
	prep(chatSendText, "SEND");
	prep(chatPendingText, "pending");
	prep(chatCloseText, "X");
	chatLogText.face()->precacheAlphaNum(emuView.renderer());
	chatLogDirty = true;
	chatInputDirty = true;
	chatNeedsPrepare = false;
}

void EmuViewController::updateChatOverlayTexts()
{
	if(chatLogDirty)
	{
		updateChatLogText();
		chatLogDirty = false;
	}
	if(chatInputDirty)
	{
		chatInputShown = chatDraft.empty() ? std::string{"[ tap here to type ]"} : chatDraft;
		chatInputText.resetString(chatInputShown);
		chatInputText.makeGlyphs();
		chatInputText.compile({.maxLineSize = std::max(1, int(chatInputRect.size().x) - chatPadW * 2)});
		chatInputDirty = false;
	}
}

bool EmuViewController::chatInputEvent(const Input::Event &e)
{
	auto *motionEv = e.motionEvent();
	if(!motionEv || !motionEv->isPointer())
		return false;
	auto pos = motionEv->pos();
	if(motionEv->state() == Input::Action::PUSHED && !chatPanelRect.overlaps(pos))
	{
		// 点面板外面就关闭（multiness 里也是再点一次信封关掉）
		toggleChatOverlay();
		return true;
	}
	if(chatCloseRect.overlaps(pos))
	{
		if(motionEv->state() == Input::Action::PUSHED)
			toggleChatOverlay();
		return true;
	}
	if(chatLogRect.overlaps(pos))
	{
		if(motionEv->state() == Input::Action::PUSHED)
		{
			chatDragStartY = pos.y;
			chatDragStartScroll = chatScroll;
		}
		else if(motionEv->moved())
		{
			auto lineH = std::max<int>(1, chatLogText.face()->nominalHeight());
			int delta = (pos.y - chatDragStartY) / lineH;
			chatScroll = std::max(0, chatDragStartScroll + delta);
			chatLogDirty = true;
			emuView.postDraw();
		}
		return true;
	}
	if(motionEv->state() != Input::Action::PUSHED)
		return true;
	if(chatInputRect.overlaps(pos))
	{
		openChatInputField();
		return true;
	}
	if(chatSendRect.overlaps(pos))
	{
		if(chatField)
			chatField->finish();
		if(onChatSend && chatDraft.size())
		{
			onChatSend(chatDraft);
			chatDraft.clear();
			chatPendingFrames = 150;
		}
		emuView.postDraw();
		return true;
	}
	return true;
}

void EmuViewController::placeChatButton()
{
	auto *vCtrl = inputView.activeVController();
	if(!vCtrl)
		return;
	WRect anchor{};
	bool found = false;
	for(auto &e : vCtrl->guiElements())
	{
		e.visit(overloaded
		{
			[&](VControllerUIButtonGroup &grp)
			{
				for(auto &btn : grp.buttons)
				{
					if(!btn.key.codes[0])
						continue;
					if(AppKeyCode(btn.key.codes[0]) != AppKeyCode::openMenu)
						continue;
					anchor = btn.realBounds();
					found = true;
				}
			},
			[](auto &) {}
		});
		if(found)
			break;
	}
	if(!found)
		return;
	int btnW = (int)anchor.size().x;
	int btnH = (int)anchor.size().y;
	if(btnW <= 0 || btnH <= 0)
		return;
	WRect r{{}, {btnW, btnH}};
	r.setPos({anchor.pos(LC2DO).x - btnW - 8, anchor.pos(LC2DO).y}, LC2DO);
	chatBtnRect = r;
	chatBtnBg.write(0, {.bounds = r.as<int16_t>()});
}

void EmuViewController::drawChatButton(Gfx::RendererCommands &__restrict__ cmds) const
{
	if(chatBtnRect.size().x <= 0)
		return;
	using namespace Gfx;
	cmds.basicEffect().disableTexture(cmds);
	cmds.set(BlendMode::ALPHA);
	cmds.setColor({1., 1., 1., .30});
	cmds.drawQuad(chatBtnBg, 0);
	cmds.basicEffect().enableAlphaTexture(cmds);
	chatBtnText.draw(cmds, chatBtnRect.pos(LC2DO), LC2DO, ColorName::WHITE);
}

void EmuViewController::pushAndShowOverEmulation(std::unique_ptr<View> v, const Input::Event &e)
{
	if(!v)
		return;
	auto *vPtr = v.get();
	uiOverEmu = true;
	viewStack.pushAndShow(std::move(v), e, false, true);
	// 游戏画面上的视图不会走 EmuViewController::prepareDraw，手动准备字形，
	// 否则第一帧只有背景灰框
	vPtr->prepareDraw();
	emuView.postDraw();
}
}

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
import imagine;

namespace EmuEx
{

using namespace IG;

constexpr SystemLogger log{"EmuViewController"};

EmuViewController::EmuViewController(ViewAttachParams viewAttach,
	VController &vCtrl, EmuVideoLayer &videoLayer, EmuSystem &sys):
	emuView{viewAttach, &videoLayer, sys},
	inputView{viewAttach, vCtrl, videoLayer},
	popup{viewAttach},
	viewStack{viewAttach, app()},
	chatPlayersText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatLogText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatDraftText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatSendText{viewAttach.rendererTask, &viewAttach.viewManager.defaultFace},
	chatQuads{viewAttach.rendererTask, {.size = 5}},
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
		if(auto *motionEv = e.motionEvent(); motionEv && motionEv->isPointer())
		{
			auto pos = motionEv->pos();
			if(chatBtnRect.overlaps(pos))
			{
				if(motionEv->state() == Input::Action::PUSHED)
					toggleChatOverlay();
				return true;
			}
			if(chatVisible)
			{
				if(chatInputEvent(e))
					return true;
			}
		}
		return inputView.inputEvent(e);
	}
	return viewStack.inputEvent(e);
}

bool EmuViewController::extraWindowInputEvent(const Input::Event &e)
{
	if(showingEmulation && e.keyEvent())
	{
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
		chatPlayersText.makeGlyphs();
		chatLogText.makeGlyphs();
		chatSendText.makeGlyphs();
		for(auto *t : {&chatPlayersText, &chatLogText, &chatSendText})
			t->face()->precacheAlphaNum(emuView.renderer());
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
	chatVisible = !chatVisible;
	if(chatVisible)
	{
		placeChatPanel();
		if(chatPlayersProvider)
			chatPlayers = chatPlayersProvider();
		chatPlayersText.resetString(chatPlayers.empty() ? std::string{"Players\n1P  --\n2P  --"} : chatPlayers);
		chatPlayersText.compile();
		chatSendText.resetString("Send");
		chatSendText.compile();
		updateChatLogText();
	}
	else if(chatField)
	{
		chatField->cancel();
		chatField.reset();
	}
	emuView.postDraw();
}

void EmuViewController::pushChatMessage(std::string_view str)
{
	chatMsgs[chatMsgNext % chatMsgs.size()] = std::string{str};
	chatMsgNext++;
	if(chatVisible)
	{
		updateChatLogText();
		emuView.postDraw();
	}
}

void EmuViewController::updateChatLogText()
{
	std::string str;
	unsigned count = chatMsgNext < chatMsgs.size() ? chatMsgNext : (unsigned)chatMsgs.size();
	for(unsigned i = 0; i < count; i++)
	{
		unsigned idx = (chatMsgNext - count + i) % chatMsgs.size();
		if(chatMsgs[idx].empty())
			continue;
		str += chatMsgs[idx];
		if(str.empty() || str.back() != '\n')
			str += '\n';
	}
	if(str.empty())
		str = "(no messages)";
	chatLogText.resetString(str);
	chatLogText.compile({.maxLineSize = std::max(1, int(chatLogRect.size().x) - 20)});
}

void EmuViewController::placeChatPanel()
{
	auto vr = emuView.viewRect();
	int pad = std::max<int>(6, vr.size().x / 80);
	int w = int(vr.size().x * 0.88f);
	int h = int(vr.size().y * 0.90f);
	WRect panel{{0, 0}, {w, h}};
	panel.setPos(vr.pos(C2DO), C2DO);
	int playersW = int(w * 0.24f);
	int topH = int(h * 0.72f);
	int inputH = h - topH - pad * 2;
	int sendW = int(w * 0.18f);
	chatPanelRect = panel;
	chatPlayersRect = {{panel.x, panel.y}, {playersW, h}};
	chatLogRect = {{panel.x + playersW + pad, panel.y}, {w - playersW - pad * 2, topH}};
	chatInputRect = {{panel.x + playersW + pad, panel.y + topH + pad}, {w - playersW - pad * 3 - sendW, inputH}};
	chatSendRect = {{panel.x + w - pad - sendW, panel.y + topH + pad}, {sendW, inputH}};
	chatQuads.write(0, {.bounds = chatPanelRect.as<int16_t>()});
	chatQuads.write(1, {.bounds = chatPlayersRect.as<int16_t>()});
	chatQuads.write(2, {.bounds = chatLogRect.as<int16_t>()});
	chatQuads.write(3, {.bounds = chatInputRect.as<int16_t>()});
	chatQuads.write(4, {.bounds = chatSendRect.as<int16_t>()});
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
		},
		chatDraft.c_str(), "Message",
		chatLogText.face()->fontSettings().pixelHeight());
	chatField->place(chatInputRect);
}

bool EmuViewController::chatInputEvent(const Input::Event &e)
{
	auto *motionEv = e.motionEvent();
	if(!motionEv || !motionEv->isPointer())
		return false;
	auto pos = motionEv->pos();
	if(!chatPanelRect.overlaps(pos))
		return false;
	if(motionEv->state() != Input::Action::PUSHED)
		return true;
	if(chatInputRect.overlaps(pos))
	{
		openChatInputField();
		return true;
	}
	if(chatSendRect.overlaps(pos))
	{
		// 先让输入框提交当前内容，再发送
		if(chatField)
			chatField->finish();
		if(onChatSend && chatDraft.size())
		{
			onChatSend(chatDraft);
			chatDraft.clear();
		}
		emuView.postDraw();
		return true;
	}
	return true;
}

void EmuViewController::drawChatOverlay(Gfx::RendererCommands &__restrict__ cmds) const
{
	if(!chatVisible)
		return;
	using namespace Gfx;
	cmds.basicEffect().disableTexture(cmds);
	cmds.set(BlendMode::ALPHA);
	struct { int idx; Gfx::Color color; } quads[]
	{
		{0, {.18f, .18f, .18f, .96f}}, // 背景（深灰）
		{1, {.26f, .26f, .26f, .96f}}, // 玩家列表（比背景亮一点）
		{2, {.26f, .26f, .26f, .96f}}, // 聊天框
		{3, {.97f, .97f, .97f, .97f}}, // 输入框（白）
		{4, {.72f, .72f, .72f, .97f}}, // 发送按钮（浅灰）
	};
	for(auto &q : quads)
	{
		cmds.setColor(q.color);
		cmds.drawQuad(chatQuads, q.idx);
	}
	cmds.basicEffect().enableAlphaTexture(cmds);
	if(chatPlayersText.isVisible())
		chatPlayersText.draw(cmds, chatPlayersRect.pos(LC2DO) + WPt{10, 10}, LC2DO, ColorName::WHITE);
	if(chatLogText.isVisible())
		chatLogText.draw(cmds, chatLogRect.pos(LC2DO) + WPt{10, 10}, LC2DO, ColorName::WHITE);
	if(chatSendText.isVisible())
		chatSendText.draw(cmds, chatSendRect.pos(C2DO), C2DO, ColorName::BLACK);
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
}

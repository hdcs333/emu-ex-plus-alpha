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

#include <emuframework/EmuInputView.hh>
#include <emuframework/EmuView.hh>
#include <emuframework/EmuAppHelper.hh>
#ifndef IG_USE_MODULE_IMAGINE
#include <imagine/gui/ViewStack.hh>
#include <imagine/gui/ToastView.hh>
#include <imagine/gfx/GfxText.hh>
#include <imagine/gfx/Quads.hh>
#include <imagine/input/TextField.hh>

#ifndef IG_USE_MODULE_STD
#include <array>
#include <string>
#include <string_view>
#include <functional>
#include <memory>
#include <algorithm>
#endif

namespace IG
{
class AppContext;
class Screen;
class Window;
class IO;
class Viewport;
}

namespace IG::Input
{
class Event;
class KeyEvent;
}
#endif

namespace EmuEx
{

using namespace IG;
class EmuApp;
class EmuAudio;
class EmuSystem;
struct WindowData;
struct FrameRateConfig;
class MainMenuView;

class EmuMenuViewStack : public ViewStack
{
public:
	EmuMenuViewStack(ViewAttachParams, EmuApp &);
	bool inputEvent(const Input::Event&) final;
	constexpr EmuApp &app() { return *emuAppPtr; }

protected:
	EmuApp *emuAppPtr;
};

class EmuViewController final: public ViewController, public EmuAppHelper
{
public:
	EmuViewController(ViewAttachParams, VController &, EmuVideoLayer &, EmuSystem &);
	void pushAndShow(std::unique_ptr<View>, const Input::Event &, bool needsNavView, bool isModal = false) final;
	using ViewController::pushAndShow;
	void pushAndShowModal(std::unique_ptr<View>, const Input::Event &, bool needsNavView);
	void pushAndShowModal(std::unique_ptr<View>, bool needsNavView);
	void pop() final;
	void popTo(View &v) final;
	void dismissView(View &v, bool refreshLayout) final;
	void dismissView(int idx, bool refreshLayout) final;
	bool inputEvent(const Input::Event&) final;
	bool extraWindowInputEvent(const Input::Event &e);
	void showEmulationView();
	void showMenuView(bool updateTopView);
	void placeEmuViews();
	void placeElements();
	void updateMainWindowViewport(Window &, Viewport, Gfx::RendererTask &);
	void updateExtraWindowViewport(Window &, Viewport, Gfx::RendererTask &);
	bool drawMainWindow(Window &win, WindowDrawParams, Gfx::RendererTask &);
	bool drawExtraWindow(Window &win, WindowDrawParams, Gfx::RendererTask &);
	void popToSystemActionsMenu();
	void postDrawToEmuWindows();
	Screen *emuWindowScreen() const;
	Window &emuWindow() const;
	WindowData &emuWindowData();
	bool hasModalView() const;
	void popModalViews();
	void prepareDraw();
	void popToRoot();
	void showNavView(bool show);
	void setShowNavViewBackButton(bool show);
	void showSystemActionsView(ViewAttachParams, const Input::Event &);
	void onInputDevicesChanged();
	void onSystemCreated();
	void onSystemClosed();
	MainMenuView &mainMenu();
	bool isMenuDismissKey(const Input::KeyEvent &) const;
	ApplicationContext appContext() const;
	bool isShowingEmulation() const { return showingEmulation; }
	void onHide();
	void movePopupToWindow(Window &win);
	void moveEmuViewToWindow(Window &win);
	View &top() const { return viewStack.top(); }

	// ---- 游戏内聊天面板（画在游戏画面之上，不暂停游戏） ----
	void toggleChatOverlay();
	void pushChatMessage(std::string_view str);
	bool isChatOverlayVisible() const { return chatVisible; }
	void setChatSendHandler(std::function<void(std::string_view)> func) { onChatSend = std::move(func); }
	void setChatPlayers(std::string text) { chatPlayers = std::move(text); }
	void setChatPlayersProvider(std::function<std::string()> func) { chatPlayersProvider = std::move(func); }
	void setChatViewFactory(std::function<std::unique_ptr<View>(ViewAttachParams)> func) { chatViewFactory = std::move(func); }
	void pushAndShowOverEmulation(std::unique_ptr<View> v, const Input::Event &e);
	bool isUiOverEmulation() const { return uiOverEmu; }

public:
	EmuView emuView;
	EmuInputView inputView;
	ToastView popup;
	ConditionalMember<Gfx::supportsPresentationTime, SteadyClockTimePoint> presentTime{};
protected:
	EmuMenuViewStack viewStack;
	bool showingEmulation{};
public:
	bool drawBlankFrame{};

	static constexpr bool HAS_USE_RENDER_TIME = Config::envIsLinux
		|| (Config::envIsAndroid && Config::ENV_ANDROID_MIN_SDK < 16);

	void configureWindowForEmulation(Window&, bool running);
	EmuVideoLayer &videoLayer() const;

private:
	bool chatVisible{};
	Gfx::Text chatPlayersText, chatLogText, chatDraftText, chatSendText, chatCloseText, chatInputText;
	Gfx::IQuads chatBgQuad, chatPlayersQuad, chatLogQuad, chatInputQuad, chatSendQuad, chatCloseQuad;
	WRect chatPanelRect{}, chatPlayersRect{}, chatLogRect{}, chatInputRect{}, chatSendRect{}, chatCloseRect{};
	std::array<std::string, 24> chatMsgs{};
	unsigned chatMsgNext{};
	std::string chatDraft;
	int chatScroll{};
	int chatDragStartY{};
	int chatDragStartScroll{};
	std::string chatPlayers;
	std::function<void(std::string_view)> onChatSend;
	std::function<std::string()> chatPlayersProvider;
	std::function<std::unique_ptr<View>(ViewAttachParams)> chatViewFactory;
	bool uiOverEmu{};
	std::unique_ptr<Input::TextField> chatField;
	Gfx::Text chatBtnText;
	Gfx::IQuads chatBtnBg;
	WRect chatBtnRect{};
	void placeChatPanel();
	void placeChatButton();
	void drawChatButton(Gfx::RendererCommands &cmds) const;
	void drawChatOverlay(Gfx::RendererCommands &cmds);
	bool chatInputEvent(const Input::Event &e);
	void updateChatLogText();
	void openChatInputField();
};

}

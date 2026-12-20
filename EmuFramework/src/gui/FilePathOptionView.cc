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

#include <emuframework/FilePathOptionView.hh>
#include <emuframework/FilePicker.hh>
#include <emuframework/UserPathSelectView.hh>
import pathUtils;
import imagine;

namespace EmuEx
{

constexpr SystemLogger log{"FilePathOptionView"};

static FS::FileString savePathStrToDisplayName(ApplicationContext ctx, std::string_view savePathStr)
{
	if(savePathStr.size())
	{
		if(savePathStr == optionSavePathDefaultToken)
			return "应用文件夹";
		else
			return ctx.fileUriDisplayName(savePathStr);
	}
	else
	{
		return "游戏内容文件夹";
	}
}

static auto savesMenuName(ApplicationContext ctx, std::string_view savePath)
{
	return std::format("存档：{}", savePathStrToDisplayName(ctx, savePath));
}

static auto screenshotsMenuName(ApplicationContext ctx, std::string_view userPath)
{
	return std::format("截图：{}", userPathToDisplayName(ctx, userPath));
}

FilePathOptionView::FilePathOptionView(ViewAttachParams attach, bool customMenu):
	TableView{"文件路径选项", attach, item},
	savePath
	{
		savesMenuName(appContext(), system().userSaveDirectory()), attach,
		[this](const Input::Event &e)
		{
			auto multiChoiceView = makeViewWithName<TextTableView>("存档", 4);
			multiChoiceView->appendItem("选择文件夹",
				[this](const Input::Event &e)
				{
					auto fPicker = makeView<FilePicker>(FSPicker::Mode::DIR, NameFilterFunc{}, e);
					auto userSavePath = system().userSaveDirectory();
					fPicker->setPath(userSavePath.size() && userSavePath != optionSavePathDefaultToken ? userSavePath
						: app().contentSearchPath, e);
					fPicker->setOnSelectPath(
						[this](FSPicker &picker, CStringView path, [[maybe_unused]] std::string_view displayName, const Input::Event&)
						{
							if(!hasWriteAccessToDir(path))
							{
								app().postErrorMessage("此文件夹无写入权限");
								return;
							}
							system().setUserSaveDirectory(path);
							onSavePathChange(path);
							picker.popTo();
							dismissPrevious();
							picker.dismiss();
						});
					pushAndShowModal(std::move(fPicker), e);
				});
			multiChoiceView->appendItem("与游戏内容相同",
				[this](View &view)
				{
					system().setUserSaveDirectory("");
					onSavePathChange("");
					view.dismiss();
				});
			multiChoiceView->appendItem("应用文件夹",
				[this](View &view)
				{
					system().setUserSaveDirectory(optionSavePathDefaultToken);
					onSavePathChange(optionSavePathDefaultToken);
					view.dismiss();
				});
			multiChoiceView->appendItem("旧版游戏数据文件夹",
				[this](View&, const Input::Event &e)
				{
					pushAndShowModal(makeView<YesNoAlertView>(
						std::format("请选择旧版应用的“Game Data/{}”文件夹以使用其现有存档"
							"，并转换为常规存档路径（只需执行一次）", system().shortSystemName()),
						YesNoAlertView::Delegates
						{
							.onYes = [this](const Input::Event &e)
							{
								auto fPicker = makeView<FilePicker>(FSPicker::Mode::DIR, NameFilterFunc{}, e);
								fPicker->setPath("");
								fPicker->setOnSelectPath(
									[this](FSPicker &picker, CStringView path, [[maybe_unused]] std::string_view displayName, const Input::Event&)
									{
										auto ctx = appContext();
										if(!hasWriteAccessToDir(path))
										{
											app().postErrorMessage("此文件夹无写入权限");
											return;
										}
										if(ctx.fileUriDisplayName(path) != system().shortSystemName())
										{
											app().postErrorMessage(std::format("请选择 {} 文件夹", system().shortSystemName()));
											return;
										}
										EmuApp::updateLegacySavePath(ctx, path);
										system().setUserSaveDirectory(path);
										onSavePathChange(path);
										picker.popTo();
										dismissPrevious();
										picker.dismiss();
									});
								pushAndShowModal(std::move(fPicker), e);
							}
						}), e);
				});
			pushAndShow(std::move(multiChoiceView), e);
			postDraw();
		}
	},
	screenshotPath
	{
		screenshotsMenuName(appContext(), app().userScreenshotPath), attach,
		[this](const Input::Event &e)
		{
			pushAndShow(makeViewWithName<UserPathSelectView>("截图", app().screenshotDirectory(),
				[this](CStringView path)
				{
					log.info("set screenshots path:{}", path);
					app().userScreenshotPath = path;
					screenshotPath.compile(screenshotsMenuName(appContext(), path));
				}), e);
		}
	}
{
	if(!customMenu)
	{
		loadStockItems();
	}
}

void FilePathOptionView::loadStockItems()
{
	item.emplace_back(&savePath);
	item.emplace_back(&screenshotPath);
}

void FilePathOptionView::onSavePathChange(std::string_view path)
{
	if(path == optionSavePathDefaultToken)
	{
		app().postMessage(4, false, std::format("应用文件夹：\n{}", system().fallbackSaveDirectory()));
	}
	savePath.compile(savesMenuName(appContext(), path));
}

}

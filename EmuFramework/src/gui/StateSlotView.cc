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

#include <emuframework/StateSlotView.hh>
#include <emuframework/EmuApp.hh>
import imagine;

namespace EmuEx
{

constexpr SystemLogger log{"StateSlotView"};

static auto slotHeadingName(EmuApp& app)
{
	return std::format("Set State Slot ({})", app.stateSlot());
}

StateSlotView::StateSlotView(ViewAttachParams attach):
	TableView{"Save States", attach, menuItems},
	load
	{
		"Load State", attach,
		[this](TextMenuItem &item, View &, const Input::Event &e)
		{
			if(!item.active())
				return;
			if(app().netplayActive && !app().netplayHost)
			{
				app().postMessage(2, true, "Only Player 1 (host) can load state in LAN play");
				return;
			}
			pushAndShowModal(makeView<YesNoAlertView>("Really load state?",
				YesNoAlertView::Delegates
				{
					.onYes = [this]
					{
						auto& app = this->app();
						if(app.loadStateWithSlot(app.stateSlot()))
							app.showEmulation();
					}
				}), e);
		}
	},
	save
	{
		"Save State", attach,
		[this](const Input::Event &e)
		{
			if(app().shouldOverwriteExistingState())
			{
				doSaveState();
			}
			else
			{
				pushAndShowModal(makeView<YesNoAlertView>("Really overwrite state?",
					YesNoAlertView::Delegates{.onYes = [this]{ doSaveState(); }}), e);
			}
		}
	},
	slotHeading{slotHeadingName(app()), attach},
	menuItems
	{
		&load, &save, &slotHeading,
		&stateSlot[0], &stateSlot[1], &stateSlot[2], &stateSlot[3], &stateSlot[4],
		&stateSlot[5], &stateSlot[6], &stateSlot[7], &stateSlot[8], &stateSlot[9],
		&stateSlot[10], &stateSlot[11], &stateSlot[12], &stateSlot[13], &stateSlot[14],
		&stateSlot[15], &stateSlot[16], &stateSlot[17], &stateSlot[18], &stateSlot[19],
		&stateSlot[20], &stateSlot[21], &stateSlot[22], &stateSlot[23], &stateSlot[24],
		&stateSlot[25], &stateSlot[26], &stateSlot[27], &stateSlot[28], &stateSlot[29],
		&stateSlot[30], &stateSlot[31]
	}
{
	assume(system().hasContent());
	refreshSlots();
}

void StateSlotView::onShow()
{
	refreshSlots();
	place();
}

void StateSlotView::refreshSlot(int slot)
{
	auto &app = this->app();
	auto &sys = app.system();
	auto saveStr = sys.statePath(slot);
	auto modTimeStr = appContext().fileUriFormatLastWriteTimeLocal(saveStr);
	bool fileExists = modTimeStr.size();
	auto str = [&]()
	{
		if(fileExists)
			return std::format("{} ({})", sys.stateSlotName(slot), modTimeStr);
		else
			return std::format("{}", sys.stateSlotName(slot));
	};
	auto &s = stateSlot[slot];
	s = {str(), attachParams(), [this, slot](View&)
	{
		auto &app = this->app();
		auto &sys = app.system();
		stateSlot[app.stateSlot()].setHighlighted(false);
		stateSlot[slot].setHighlighted(true);
		app.setStateSlot(slot);
		log.info("set state slot:{}", app.stateSlot());
		slotHeading.compile(slotHeadingName(app));
		load.setActive(sys.stateExists(app.stateSlot()));
		postDraw();
	}};
	if(slot == app.stateSlot())
		load.setActive(fileExists && (!app.netplayActive || app.netplayHost));
}

void StateSlotView::refreshSlots()
{
	for(auto i: iotaCount(stateSlots))
	{
		refreshSlot(i);
	}
	stateSlot[app().stateSlot()].setHighlighted(true);
}

void StateSlotView::doSaveState()
{
	auto& app = this->app();
	auto slot = app.stateSlot();
	if(app.saveStateWithSlot(slot, false))
		app.showEmulation();
	refreshSlot(slot);
	place();
}

}

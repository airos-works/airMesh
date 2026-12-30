#include "Worker.h"
#include "IconData.h"
#include "VectorIcons.h"

#include <MobileKit.h>
#include <Application.h>
#include <CardLayout.h>
#include <CardView.h>
#include <Clipboard.h>
#include <File.h>
#include <FindDirectory.h>
#include <MenuBar.h>
#include <MessageRunner.h>
#include <Notification.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <Resources.h>
#include <SplitView.h>
#include <TextView.h>
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <set>
#include <unistd.h>

namespace {
using namespace mesh;
namespace Kit = BMobileKit;
using std::to_string;
using VectorIcons::Data;
const char* signature = "application/x-vnd.airOS-airMesh";

enum : uint32 {
	RestoreScroll = 'scrl',
	Scan = 'scan',
	USB = 'usbp',
	TCP = 'tcph',
	Choose = 'pick',
	Connect = 'conn',
	Cancel = 'stop',
	Select = 'slct',
	Back = 'back',
	Filter = 'filt',
	Compose = 'body',
	Send = 'send',
	More = 'more',
	Info = 'info',
	Refresh = 'sync',
	Add = 'plus',
	AddPeer = 'peer',
	AddGroup = 'chan',
	Radio = 'radi',
	Rename = 'name',
	Tune = 'tune',
	Power = 'powr',
	ClockSync = 'time',
	Advert = 'advt',
	Flood = 'flod',
	Nearby = 'near',
	CopyKey = 'copy',
	Remove = 'remv',
	Favorite = 'star',
	Reset = 'path',
	Share = 'shar',
	Clear = 'cler',
	Login = 'logn',
	Command = 'rcmd',
	Console = 'ccli',
	Notify = 'ntfy',
	Find = 'find',
	Apply = 'aply',
	Dismiss = 'done',
	Open = 'open',
	RadioInfo = 'rinf',
	TargetInfo = 'tinf',
	Discovered = 'dscv',
	Private = 'priv',
	Sensors = 'sens',
	RemoteSensors = 'rsns',
	GPS = 'gpsm',
	GPSOnce = 'gpon',
	GPSFix = 'gpfx',
	GPSState = 'gpst',
	SearchHistory = 'hist'
};

string date(uint32_t seconds)
{
	if (!seconds)
		return "Unknown time";
	time_t stamp = seconds;
	tm result;
	char buf[64];
	if (!localtime_r(&stamp, &result))
		return "Unknown time";
	strftime(buf, sizeof(buf), "%d %b  %H:%M", &result);
	return buf;
}

string decimal(double n, int precision = 3)
{
	char buf[64];
	snprintf(buf, sizeof(buf), "%.*f", precision, n);
	return buf;
}

string kind(const Target& t)
{
	if (t.group())
		return "Channel " + to_string(t.slot);
	const char* kinds[] = { "Node", "Companion", "Repeater", "Room server", "Sensor" };
	return kinds[t.type <= 4 ? t.type : 0];
}

BStringView* label(const char* name, const string& value, bool bold = false)
{
	auto v = new BStringView(name, value.c_str());
	if (bold)
		v->SetFont(be_bold_font);
	v->SetExplicitMinSize(BSize(1, B_SIZE_UNSET));
	v->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	v->SetTruncation(B_TRUNCATE_END);
	return v;
}

void set(BStringView* view, const string& text)
{
	view->SetText(text.c_str());
	view->SetToolTip(text.c_str());
}

BTextControl* field(bool mobile, const char* name, const string& title, string value, uint32 invoke)
{
	auto v = new BTextControl(
	    name, title.c_str(), value.c_str(), invoke ? new BMessage(invoke) : nullptr);
	v->SetDivider(title.empty() ? 0 : ceilf(be_plain_font->StringWidth(title.c_str())) + 12);
	if (mobile)
		Kit::TouchTarget(v);
	return v;
}

void symbol(BControl* control, Data data)
{
	if (!data.size)
		return;
	if (auto touch = dynamic_cast<Kit::MetalButton*>(control)) {
		Kit::Icon icon;
		icon.SetVector(data.bytes, data.size);
		touch->SetIcon(icon);
	} else {
		auto bmp = VectorIcons::CreateSymbol(
		    data, VectorIcons::Size(16), ui_color(B_CONTROL_TEXT_COLOR));
		control->SetIcon(bmp);
		delete bmp;
	}
}

BControl* button(
    bool mobile, const char* name, uint32 action, Data icon = { }, bool primary = false)
{
	BControl* b;
	if (mobile) {
		auto touch = new Kit::MetalButton(name, name, new BMessage(action),
		    action == Back ? Kit::B_BACK_BUTTON : Kit::B_ROUNDED_BUTTON);
		touch->SetProminent(primary);
		touch->SetAccessibleName(name);
		b = touch;
	} else
		b = new BButton(name, name, new BMessage(action));
	symbol(b, icon);
	return b;
}

BScrollView* scroll(bool mobile, const char* name, BView* v)
{
	auto sv = mobile ? Kit::Scroll(name, v) : new BScrollView(name, v, 0, false, true);
	sv->SetExplicitMinSize(BSize(40, 30));
	return sv;
}

BTextView* document(const string& content)
{
	auto v = new BTextView("text");
	v->SetWordWrap(true);
	v->SetStylable(true);
	v->SetInsets(12, 10, 12, 10);
	v->SetViewUIColor(B_DOCUMENT_BACKGROUND_COLOR);
	v->MakeEditable(false);
	v->SetText(content.c_str());
	v->SetExplicitMinSize(BSize(1, 1));
	return v;
}

struct Field {
	string name, value;
	bool secret = false;
};

// A subset window keeps validation and the underlying radio target together.
class Form : public BWindow {
	BMessenger owner;
	BMessage result;
	std::vector<BTextControl*> inputs;
	BPoint origin;

public:
	Form(BWindow* parent, bool mobile, BMessage message, string title, string help,
	    std::vector<Field> fields, string accept)
	    : BWindow(BRect(0, 0, 460, 300), title.c_str(), B_TITLED_WINDOW_LOOK,
	          B_MODAL_SUBSET_WINDOW_FEEL,
	          B_ASYNCHRONOUS_CONTROLS | B_NOT_ZOOMABLE | B_CLOSE_ON_ESCAPE)
	    , owner(parent)
	    , result(message)
	{
		AddToSubset(parent);
		auto ok = button(mobile, accept.empty() ? "Close" : accept.c_str(),
		    accept.empty() ? Dismiss : Apply, { }, true);
		auto group = BLayoutBuilder::Group<>(this, B_VERTICAL).SetInsets(B_USE_WINDOW_INSETS);
		group.Add(label("title", title, true));
		auto details = scroll(mobile, "instructions", document(help));
		group.Add(details, 1);
		float divider = 0;
		for (auto& f : fields)
			divider = std::max(divider, ceilf(be_plain_font->StringWidth(f.name.c_str())) + 14);
		for (auto& f : fields) {
			auto input = field(mobile, f.name.c_str(), f.name, f.value, 0);
			input->SetDivider(divider);
			input->TextView()->HideTyping(f.secret);
			if (mobile) {
				Kit::KeyboardTraits traits;
				traits.secure = f.secret;
				traits.autocorrect = false;
				traits.capitalize = Kit::B_CAPITALIZE_NONE;
				if (f.name == "PIN" || f.name == "Port")
					traits.type = Kit::B_KEYBOARD_NUMBER_PAD;
				Kit::SetKeyboardTraits(input->TextView(), traits);
			}
			group.Add(input);
			inputs.push_back(input);
		}
		auto row = new BGroupView(B_HORIZONTAL);
		row->GroupLayout()->AddItem(BSpaceLayoutItem::CreateGlue());
		if (!accept.empty())
			row->GroupLayout()->AddView(button(mobile, "Cancel", Dismiss));
		row->GroupLayout()->AddView(ok);
		group.Add(row);
		if (auto b = dynamic_cast<BButton*>(ok);
		    b && message.what != Remove && message.what != Clear)
			SetDefaultButton(b);
		float h
		    = (fields.empty() ? 325 : 215) + fields.size() * (mobile ? Kit::TargetSize() + 10 : 36);
		if (mobile) {
			auto r = parent->Frame().InsetByCopy(6, 6);
			ResizeTo(r.Width(), std::min(h, r.Height()));
			MoveTo(r.left, r.top);
		} else {
			ResizeTo(std::max(440.f, be_plain_font->Size() * 37), h);
			CenterIn(parent->Frame());
		}
		if (!inputs.empty() && !mobile)
			inputs[0]->MakeFocus(true);
		origin = Frame().LeftTop();
		Show();
	}
	void MessageReceived(BMessage* m) override
	{
		if (m->what == Kit::B_MOBILE_KEYBOARD_CHANGED) {
			if (!m->GetBool("visible", false)) {
				MoveTo(origin);
				return;
			}
			auto rect = m->GetRect("frame", BRect());
			for (auto input : inputs)
				if (input->TextView()->IsFocus()) {
					float bottom = input->ConvertToScreen(input->Bounds()).bottom;
					if (rect.IsValid() && bottom >= rect.top)
						MoveBy(0, rect.top - bottom - 8);
				}
			return;
		}
		if (m->what == Apply) {
			for (auto input : inputs)
				result.AddString("field", input->Text());
			result.AddBool("apply", true);
			owner.SendMessage(&result);
		} else if (m->what != Dismiss)
			return BWindow::MessageReceived(m);
		PostMessage(B_QUIT_REQUESTED);
	}
};

// A text control also invokes its action on focus loss. Only an explicit
// Return in the editor (or the separate Send button) may transmit a draft.
class SubmitFilter : public BMessageFilter {
public:
	SubmitFilter()
	    : BMessageFilter(B_KEY_DOWN)
	{
	}
	filter_result Filter(BMessage* message, BHandler**) override
	{
		const char* bytes = message->GetString("bytes", "");
		if (*bytes != B_ENTER)
			return B_DISPATCH_MESSAGE;
		if (!message->GetInt32("be:key_repeat", 0))
			Looper()->PostMessage(Send);
		return B_SKIP_MESSAGE;
	}
};

class Logo : public BView {
	std::unique_ptr<BBitmap> image;

public:
	Logo()
	    : BView("airMesh icon", B_WILL_DRAW)
	{
		size_t n;
		auto bytes = be_app->AppResources()->LoadResource(B_VECTOR_ICON_TYPE, "BEOS:ICON", &n);
		int size = VectorIcons::Size(64);
		if (bytes)
			image.reset(VectorIcons::CreateBitmap(Data(bytes, n), size));
		SetExplicitMinSize(BSize(size - 1, size - 1));
		SetExplicitMaxSize(ExplicitMinSize());
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	}
	void Draw(BRect) override
	{
		if (image) {
			SetDrawingMode(B_OP_ALPHA);
			DrawBitmap(image.get(), BPoint(0, 0));
		}
	}
};

struct Presentation {
	bool mobile;
	BGroupView* root;
	BCardView* results = new BCardView("radios");
	BCardView* cards = new BCardView("pages");
	BStringView *status, *node, *title, *count, *sub, *hint;
	BControl *scanButton, *usb, *tcp, *cancel, *connect, *send, *info, *more, *refresh, *add,
	    *back = nullptr;
	BListView *devices, *list;
	BTextControl *search, *body;
	BTextView* messages;
	Kit::SplitView* split = nullptr;
	BMenu* meshMenu = nullptr;
	std::vector<std::pair<BControl*, Data>> icons;
	std::vector<string> ids;

	BControl* action(const char* name, uint32 what, Data icon, bool primary = false)
	{
		auto b = button(mobile, name, what, icon, primary);
		icons.emplace_back(b, icon);
		return b;
	}

	BGroupView* bar(bool bottom = false)
	{
		if (mobile)
			return new Kit::MetalBar(
			    "actions", bottom ? Kit::B_MOBILE_BOTTOM_BAR : Kit::B_MOBILE_TOP_BAR);
		auto row = new BGroupView(B_HORIZONTAL, B_USE_HALF_ITEM_SPACING);
		row->GroupLayout()->SetInsets(B_USE_DEFAULT_SPACING);
		return row;
	}

	BListView* table(const char* name, uint32 action)
	{
		if (mobile)
			return new Kit::TableView(name);
		auto v = new BListView(name);
		v->SetSelectionMessage(new BMessage(action));
		v->SetInvocationMessage(new BMessage(action));
		return v;
	}

	explicit Presentation(bool touch)
	    : mobile(touch)
	{
		root = new BGroupView("root", B_VERTICAL, 0);
		root->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		if (!mobile) {
			auto menus = new BMenuBar("menu");
			auto app = new BMenu("airMesh");
			app->AddItem(new BMenuItem("About airMesh…", new BMessage(B_ABOUT_REQUESTED)));
			app->AddItem(new BMenuItem("Quit", new BMessage(B_QUIT_REQUESTED), 'Q'));
			menus->AddItem(app);
			meshMenu = new BMenu("Mesh");
			auto item = [&](const char* name, uint32 what, char shortcut) {
				meshMenu->AddItem(new BMenuItem(name, new BMessage(what), shortcut));
			};
			item("Find…", Find, 'F');
			item("Refresh", Refresh, 'R');
			item("Add contact…", AddPeer, 'N');
			item("Join channel…", AddGroup, 'J');
			meshMenu->AddSeparatorItem();
			item("Advertise…", Advert, 'G');
			item("Radio settings…", Radio, ',');
			meshMenu->AddItem(
			    new VectorIcons::MenuItem("Disconnect", new BMessage(Cancel), kPowerIcon, 'D'));
			menus->AddItem(meshMenu);
			root->GroupLayout()->AddView(menus);
		}
		cards->CardLayout()->AddView(setup());
		cards->CardLayout()->AddView(chat());
		root->GroupLayout()->AddView(cards, 1);
		auto bottom = new BGroupView(B_HORIZONTAL);
		bottom->GroupLayout()->SetInsets(B_USE_DEFAULT_SPACING, B_USE_HALF_ITEM_SPACING);
		status = label("status", "Choose how to connect to your MeshCore radio.");
		bottom->GroupLayout()->AddView(status, 1);
		root->GroupLayout()->AddView(bottom);
	}

	BView* setup()
	{
		auto panel = new BGroupView(B_VERTICAL);
		auto content = new BGroupView(B_VERTICAL);
		content->SetExplicitMaxSize(BSize(be_plain_font->Size() * 48, B_SIZE_UNLIMITED));
		auto heading = label("heading", "Connect a radio", true);
		BFont font(be_bold_font);
		font.SetSize(font.Size() * 1.5f);
		heading->SetFont(&font);
		scanButton = action("Bluetooth", Scan, kBluetoothIcon, true);
		usb = action("USB", USB, kUsbIcon);
		tcp = action("TCP", TCP, kEthernetIcon);
		devices = table("radios", Choose);
		hint = label("hint", "Choose your MeshCore companion connection.");
		auto empty = new BGroupView(B_VERTICAL);
		auto help = label("help", "WisMesh Tag", true);
		auto line = label("ble", "For BLE firmware, choose Bluetooth.");
		auto line2 = label("usb", "For USB firmware, connect a data cable.");
		for (auto v : { help, line, line2 })
			v->SetAlignment(B_ALIGN_CENTER);
		BLayoutBuilder::Group<>(empty, B_VERTICAL, B_USE_HALF_ITEM_SPACING)
		    .AddGlue()
		    .Add(new Logo)
		    .Add(help)
		    .Add(line)
		    .Add(line2)
		    .AddGlue();
		results->CardLayout()->AddView(empty);
		results->CardLayout()->AddView(scroll(mobile, "results", devices));
		connect = action("Connect", Connect, kRadioHandheldIcon, true);
		cancel = button(mobile, "Cancel", Cancel);
		BLayoutBuilder::Group<>(content, B_VERTICAL)
		    .Add(heading)
		    .Add(hint)
		    .AddGroup(B_HORIZONTAL, B_USE_HALF_ITEM_SPACING)
		    .Add(scanButton, 1)
		    .Add(usb, 1)
		    .Add(tcp, 1)
		    .End()
		    .Add(results, 1)
		    .AddGroup(B_HORIZONTAL)
		    .AddGlue()
		    .Add(cancel)
		    .Add(connect)
		    .End();
		BLayoutBuilder::Group<>(panel, B_HORIZONTAL, 0)
		    .SetInsets(B_USE_WINDOW_INSETS)
		    .AddGlue(.01)
		    .Add(content, 1)
		    .AddGlue(.01);
		return panel;
	}

	BView* chat()
	{
		auto master = new BGroupView(B_VERTICAL, 0);
		auto header = bar();
		node = label("node", "", true);
		more = action("Radio", More, kRadioHandheldIcon);
		header->GroupLayout()->AddView(node, 1);
		header->GroupLayout()->AddView(more);
		auto filter = new BGroupView(B_HORIZONTAL);
		filter->GroupLayout()->SetInsets(B_USE_DEFAULT_SPACING);
		search = field(mobile, "search", "Find", "", 0);
		search->SetModificationMessage(new BMessage(Filter));
		search->SetModificationDelay(150000);
		filter->GroupLayout()->AddView(search);
		list = table("conversations", Select);
		auto foot = bar(true);
		refresh = action("Refresh", Refresh, kRefreshIcon);
		add = action("Add", Add, kPlusIcon);
		foot->GroupLayout()->AddView(refresh, 1);
		foot->GroupLayout()->AddView(add, 1);
		BLayoutBuilder::Group<>(master, B_VERTICAL, 0)
		    .Add(header)
		    .Add(filter)
		    .Add(scroll(mobile, "targets", list), 1)
		    .Add(foot);

		auto detail = new BGroupView(B_VERTICAL, 0);
		auto head = bar();
		if (mobile) {
			back = button(true, "Chats", Back);
			head->GroupLayout()->AddView(back);
		}
		auto name = new BGroupView(B_VERTICAL, 0);
		title = label("name", "", true);
		sub = label("detail", "");
		name->GroupLayout()->AddView(title);
		name->GroupLayout()->AddView(sub);
		head->GroupLayout()->AddView(name, 1);
		info = action("Details", Info, kInformationIcon);
		head->GroupLayout()->AddView(info);
		messages = document("");
		auto compose = bar(true);
		body = field(mobile, "message", "", "", 0);
		body->TextView()->AddFilter(new SubmitFilter);
		if (mobile) {
			Kit::KeyboardTraits traits;
			traits.returnKey = Kit::B_RETURN_SEND;
			Kit::SetKeyboardTraits(body->TextView(), traits);
		}
		body->TextView()->SetMaxBytes(1024);
		body->SetModificationMessage(new BMessage(Compose));
		body->SetToolTip("Write a message and press Enter to send");
		count = new BStringView("bytes", "0/160");
		send = action("Send", Send, kSendIcon, true);
		compose->GroupLayout()->AddView(body, 1);
		compose->GroupLayout()->AddView(count);
		compose->GroupLayout()->AddView(send);
		BLayoutBuilder::Group<>(detail, B_VERTICAL, 0)
		    .Add(head)
		    .Add(scroll(mobile, "history", messages), 1)
		    .Add(compose);
		if (mobile)
			return split = new Kit::SplitView("conversations", master, detail);
		auto panes = new BSplitView(B_HORIZONTAL, 0);
		master->SetExplicitMinSize(BSize(215, 160));
		detail->SetExplicitMinSize(BSize(310, 160));
		master->SetExplicitPreferredSize(BSize(300, 350));
		panes->AddChild(master, 0.34f);
		panes->AddChild(detail, 0.66f);
		panes->SetCollapsible(false);
		return panes;
	}
};

void clearRows(BListView* list)
{
	if (auto table = dynamic_cast<Kit::TableView*>(list))
		table->RemoveRows();
	else
		while (auto row = list->RemoveItem(int32(0)))
			delete row;
}

class SymbolRow : public Kit::TableRow {
	Data art;
	bool selected = false;
	void paintIcon()
	{
		auto color = ui_color(selected ? B_LIST_SELECTED_ITEM_TEXT_COLOR : B_LIST_ITEM_TEXT_COLOR);
		std::unique_ptr<BBitmap> bmp(VectorIcons::CreateSymbol(art, VectorIcons::Size(24), color));
		SetIcon(bmp.get());
	}

public:
	SymbolRow(const char* title, const char* detail, BMessage* action, Data icon)
	    : Kit::TableRow(title, detail, action)
	    , art(icon)
	{
		paintIcon();
	}
	void DrawItem(BView* owner, BRect frame, bool complete) override
	{
		if (selected != IsSelected()) {
			selected = IsSelected();
			paintIcon();
		}
		Kit::TableRow::DrawItem(owner, frame, complete);
	}
};

void row(BListView* list, string title, string detail, Data icon, BMessage* action, int unread = 0)
{
	auto item = new SymbolRow(title.c_str(), detail.c_str(), action, icon);
	if (unread)
		item->SetBadge(to_string(unread).c_str(), Kit::B_TONE_INFO);
	list->AddItem(item);
}

class Window : public BWindow {
	Worker worker;
	Presentation desktop { false }, touch { true };
	Kit::TouchPresentation mode;
	Presentation* ui = &desktop;
	bool active = false, ready = false, quitting = false, sending = false;
	bool detail = false, notify = true, scrollPending = false;
	int device = -1;
	std::vector<Endpoint> devices;
	Endpoint endpoint;
	Node node;
	std::deque<Entry> history;
	string selected, status, query, prefs, pending, pendingBody, historyQuery;
	std::map<string, string> drafts;
	std::map<string, int> unread;
	std::map<string, float> offset;

public:
	Window()
	    : BWindow(BRect(100, 80, 972, 646), "airMesh", B_TITLED_WINDOW, B_ASYNCHRONOUS_CONTROLS)
	    , worker(BMessenger(this))
	    , mode(this, desktop.root, touch.root)
	{
		SetSizeLimits(560, 10000, 350, 10000);
		CenterOnScreen();
		BPath p;
		if (find_directory(B_USER_SETTINGS_DIRECTORY, &p) == B_OK) {
			p.Append("airMesh_prefs");
			prefs = p.Path();
			BMessage data;
			BFile f(prefs.c_str(), B_READ_ONLY);
			if (data.Unflatten(&f) == B_OK) {
				notify = data.GetBool("notify", true);
				Endpoint ep;
				ep.address = data.GetString("address", "");
				ep.label = data.GetString("label", "");
				ep.kind = Endpoint::Kind(data.GetInt32("kind", 0));
				ep.type = data.GetInt32("type", 0);
				ep.port = data.GetInt32("port", 5000);
				ep.bonded = true;
				if (!ep.address.empty()) {
					devices.push_back(ep);
					device = 0;
				}
			}
		}
		BLayoutBuilder::Group<>(this, B_VERTICAL, 0).Add(desktop.root);
		AddShortcut(B_ESCAPE, 0, new BMessage(Back));
		Kit::PrepareWindow(this, [this](bool mobile) { present(mobile); });
		Kit::WatchIdiom(this);
		updateDevices();
		display();
		ui->scanButton->MakeFocus(true);
	}

	~Window() override { delete (mode.IsMobile() ? desktop.root : touch.root); }

	void save()
	{
		BMessage data;
		data.AddBool("notify", notify);
		data.AddString("address", endpoint.address.c_str());
		data.AddString("label", endpoint.label.c_str());
		data.AddInt32("port", endpoint.port);
		data.AddInt32("type", endpoint.type);
		data.AddInt32("kind", endpoint.kind);
		BFile f(prefs.c_str(), B_CREATE_FILE | B_ERASE_FILE | B_WRITE_ONLY);
		data.Flatten(&f);
	}

	void present(bool mobile)
	{
		if (mobile == mode.IsMobile())
			return;
		remember();
		float y = ui->list->Bounds().top;
		mode(mobile);
		ui = mobile ? &touch : &desktop;
		ui->search->SetText(query.c_str());
		updateDevices();
		display();
		if (ready) {
			rows();
			ui->list->ScrollTo(0, y);
			showChat();
		}
	}

	void remember()
	{
		if (!ready || selected.empty())
			return;
		drafts[selected] = ui->body->Text();
		auto bar = ui->messages->ScrollBar(B_VERTICAL);
		if (bar && !scrollPending && !ui->messages->IsHidden()) {
			float min, max;
			bar->GetRange(&min, &max);
			offset[selected] = bar->Value() >= max - 2 ? -1 : bar->Value();
		}
	}

	bool QuitRequested() override
	{
		if (active) {
			quitting = true;
			worker.cancel();
			tell("Closing connection…");
			return false;
		}
		be_app->PostMessage(B_QUIT_REQUESTED);
		return true;
	}

	void tell(string value)
	{
		status = value;
		set(ui->status, status);
	}

	void updateDevices()
	{
		clearRows(ui->devices);
		for (size_t i = 0; i < devices.size(); ++i) {
			auto& ep = devices[i];
			auto m = new BMessage(Choose);
			m->AddInt32("device", i);
			string method = ep.kind == Endpoint::TCP ? "TCP"
			    : ep.kind == Endpoint::USB           ? "USB serial"
			    : ep.bonded                          ? "Bluetooth · Paired"
			                                         : "Bluetooth · PIN required";
			row(ui->devices, ep.label, method,
			    ep.kind == Endpoint::USB       ? Data(kUsbIcon)
			        : ep.kind == Endpoint::TCP ? Data(kEthernetIcon)
			                                   : Data(kBluetoothIcon),
			    m);
		}
		if (device >= 0)
			ui->devices->Select(device);
		ui->results->CardLayout()->SetVisibleItem(devices.empty() ? 0 : 1);
	}

	void display()
	{
		ui->cards->CardLayout()->SetVisibleItem(ready ? 1 : 0);
		if (ui->meshMenu)
			ui->meshMenu->SetEnabled(ready);
		for (auto v : { ui->scanButton, ui->tcp, ui->usb })
			v->SetEnabled(!active);
		ui->connect->SetEnabled(!active && device >= 0);
		ui->cancel->SetEnabled(active);
		set(ui->status, status.empty() ? "Choose a connection method to get started." : status);
		if (ready) {
			string state = node.name;
			if (node.battery)
				state += "  ·  " + decimal(node.battery / 1000., 2) + " V";
			set(ui->node, state);
			if (ui->mobile) {
				ui->split->ShowDetail(detail);
				bool compact = Kit::IsCompactWidth(Bounds().Width() + 1);
				if (compact && ui->back->IsHidden(ui->back))
					ui->back->Show();
				if (!compact && !ui->back->IsHidden(ui->back))
					ui->back->Hide();
			}
		}
	}

	void rows();
	void compose();
	void showChat();
	void events();
	void start(Endpoint ep);
	void choose(string id);
	void prompt(uint32 what, string title, string help, std::vector<Field> fields = { },
	    string accept = "");
	void menu(string title, BView* anchor, std::vector<std::pair<string, uint32>> items);
	void action(uint32 what, BMessage* m);
	void MessageReceived(BMessage* m) override;
};

void Window::rows()
{
	float y = ui->list->Bounds().top;
	clearRows(ui->list);
	ui->ids.clear();
	std::map<string, Entry> latest;
	for (auto& e : history)
		latest[e.id] = e;
	for (auto& p : node.targets) {
		auto& t = p.second;
		BString hay((t.name + " " + t.id + " " + kind(t)).c_str());
		if (hay.IFindFirst(query.c_str()) >= 0 || query.empty())
			ui->ids.push_back(t.id);
	}
	std::sort(ui->ids.begin(), ui->ids.end(), [&](auto& a, auto& b) {
		auto& x = node.targets.at(a);
		auto& z = node.targets.at(b);
		if (x.favorite() != z.favorite())
			return x.favorite();
		if (latest[a].when != latest[b].when)
			return latest[a].when > latest[b].when;
		if (x.group() != z.group())
			return x.group();
		return x.group() ? x.slot < z.slot : strcasecmp(x.name.c_str(), z.name.c_str()) < 0;
	});
	for (auto& id : ui->ids) {
		auto& t = node.targets.at(id);
		auto m = new BMessage(Select);
		m->AddString("id", id.c_str());
		string preview = latest[id].body;
		if (preview.empty())
			preview = kind(t) + (t.group() ? "" : "  ·  " + id.substr(0, 8));
		else if (latest[id].outgoing)
			preview = "You  ·  " + preview;
		std::replace(preview.begin(), preview.end(), '\n', ' ');
		if (t.favorite())
			preview = "Favorite  ·  " + preview;
		row(ui->list, t.name, preview,
		    t.group()         ? Data(kMessageIcon)
		        : t.type == 1 ? Data(kAccountIcon)
		                      : Data(kRadioHandheldIcon),
		    m, unread[id]);
		if (id == selected && (!ui->mobile || !ui->split->IsCollapsed()))
			ui->list->Select(ui->list->CountItems() - 1);
	}
	if (ui->ids.empty())
		row(ui->list, query.empty() ? "No conversations" : "No matches",
		    query.empty() ? "Add a channel or contact." : "Try a name or public key.",
		    kInformationIcon, nullptr);
	if (auto bar = ui->list->ScrollBar(B_VERTICAL))
		bar->SetValue(y);
}

void Window::compose()
{
	auto it = node.targets.find(selected);
	bool can = ready && it != node.targets.end();
	int limit = can ? node.limit(it->second) : 0;
	string body = ui->body->Text();
	ui->count->SetText((to_string(body.size()) + "/" + to_string(limit)).c_str());
	ui->count->SetToolTip("UTF-8 bytes used / available");
	ui->body->SetEnabled(can);
	ui->send->SetEnabled(can && !sending && int(body.size()) <= limit
	    && body.find_first_not_of(" \t\r\n") != string::npos);
}

void Window::showChat()
{
	auto it = node.targets.find(selected);
	auto view = ui->messages;
	bool have = it != node.targets.end();
	ui->info->SetEnabled(have);
	string draft = have ? drafts[selected] : "";
	if (draft != ui->body->Text())
		ui->body->SetText(draft.c_str());
	compose();
	set(ui->title, have ? it->second.name : "Conversations");
	set(ui->sub,
	    have ? kind(it->second)
	            + (it->second.group() ? "  ·  Group chat" : "  ·  " + selected.substr(0, 12))
	         : "");
	if (!have) {
		view->SetText("Choose a conversation or add a channel or contact.");
		return;
	}
	// Style the entire transcript in one pass, including on the initial sync.
	string transcript;
	std::vector<std::pair<int32, bool>> styles;
	auto append = [&](const string& line, bool bold) {
		if (styles.empty() || styles.back().second != bold)
			styles.emplace_back(transcript.size(), bold);
		transcript += line;
	};
	if (!historyQuery.empty())
		append(
		    "Matches for “" + historyQuery + "”\nDetails → Show all messages to clear\n\n", true);
	for (auto& e : history) {
		if (e.id != selected)
			continue;
		if (!historyQuery.empty() && BString(e.body.c_str()).IFindFirst(historyQuery.c_str()) < 0)
			continue;
		string who = e.outgoing ? "You" : it->second.name, body = e.body;
		if (!e.outgoing && it->second.group()) {
			size_t pos = body.find(": ");
			if (pos > 0 && pos <= 32) {
				who = body.substr(0, pos);
				body.erase(0, pos + 2);
			}
		}
		append(who + "    ", true);
		append(date(e.when) + "   ·   " + e.status + "\n", false);
		append(body + "\n\n", false);
	}
	if (transcript.empty()) {
		append("No messages yet\n", true);
		append(it->second.group() ? "Everyone with this channel key can read your messages."
		                          : "Write a direct message below.",
		    false);
	}
	auto runs = BTextView::AllocRunArray(styles.size(), nullptr);
	if (runs) {
		for (size_t i = 0; i < styles.size(); ++i) {
			runs->runs[i].offset = styles[i].first;
			runs->runs[i].font = styles[i].second ? *be_bold_font : *be_plain_font;
			runs->runs[i].color = ui_color(B_DOCUMENT_TEXT_COLOR);
		}
	}
	view->SetText(transcript.c_str(), runs);
	BTextView::FreeRunArray(runs);
	// Wait for layout to update the scrollbar range after switching cards.
	if (!scrollPending) {
		BMessage restore(RestoreScroll);
		scrollPending = BMessageRunner::StartSending(this, &restore, 50000, 1) == B_OK;
	}
}

void Window::choose(string id)
{
	if (node.targets.find(id) == node.targets.end())
		return;
	remember();
	if (id != selected)
		historyQuery.clear();
	selected = id;
	detail = true;
	display();
	bool mark = unread[id] != 0;
	unread[id] = 0;
	if (mark)
		rows();
	showChat();
}

void Window::start(Endpoint ep)
{
	if (active)
		return;
	active = true;
	endpoint = ep;
	endpoint.pin = -1;
	tell("Connecting to " + ep.label + "…");
	display();
	worker.start(ep);
}

void Window::events()
{
	bool updateList = false, updateChat = false;
	if (ready)
		remember();
	for (auto& event : worker.updates()) {
		auto& e = event.entry;
		switch (event.what) {
		case Event::Devices:
			devices = std::move(event.devices);
			device = devices.empty() ? -1 : 0;
			updateDevices();
			tell(device < 0 ? "No radios found. Wake the companion and try again."
			                : "Choose a radio to connect.");
			break;
		case Event::Done:
			active = ready = sending = false;
			if (!event.info.empty()) {
				tell(event.info);
				if (ui->mobile && event.info != "Disconnected" && !quitting)
					prompt(0, "Connection failed", event.info);
			}
			if (quitting)
				PostMessage(B_QUIT_REQUESTED);
			break;
		case Event::Failed:
			sending = false;
			tell(event.info);
			if (event.info == "Link lost. Reconnecting…")
				ready = false;
			break;
		case Event::Status:
			tell(event.info);
			break;
		case Event::Reply:
			prompt(0, "Radio response", event.info);
			break;
		case Event::Ready:
			if (node.id != event.node.id) {
				drafts.clear();
				offset.clear();
				unread.clear();
				selected.clear();
				historyQuery.clear();
				query.clear();
				ui->search->SetText("");
				detail = false;
			}
			ready = true;
			endpoint.bonded = true;
			devices = { endpoint };
			device = 0;
			updateDevices();
			save();
			history = std::move(event.history);
			tell("Connected to " + event.node.name + "  ·  " + event.node.hardware);
			[[fallthrough]];
		case Event::Updated:
			node = std::move(event.node);
			if (!node.targets.count(selected)) {
				selected.clear();
				int slot = 256;
				for (auto& t : node.targets)
					if (t.second.group() && t.second.slot < slot) {
						selected = t.first;
						slot = t.second.slot;
					}
				if (!node.targets.empty() && selected.empty())
					selected = node.targets.begin()->first;
			}
			if (!event.info.empty())
				tell(event.info);
			updateChat = updateList = true;
			break;
		case Event::History:
			history = std::move(event.history);
			updateChat = updateList = true;
			break;
		case Event::Ack:
			for (auto& old : history)
				if (old.outgoing && old.id == e.id && old.when == e.when)
					old = e;
			updateChat |= selected == e.id;
			break;
		case Event::Received:
		case Event::Accepted: {
			history.push_back(e);
			if (history.size() > 2000)
				history.pop_front();
			if (e.outgoing) {
				sending = false;
				if (e.id == pending && e.body == pendingBody && drafts[e.id] == pendingBody)
					drafts[e.id].clear();
				pending.clear();
				offset[e.id] = -1;
			} else {
				bool visible
				    = e.id == selected && (!ui->mobile || !ui->split->IsCollapsed() || detail);
				if (!visible || !IsActive())
					++unread[e.id];
				if (!IsActive() && notify) {
					BNotification note(B_INFORMATION_NOTIFICATION);
					note.SetGroup("airMesh");
					note.SetTitle("New mesh message");
					note.SetContent("Open airMesh to read it.");
					note.SetMessageID(e.id.c_str());
					note.SetOnClickApp(signature);
					BMessage click(Open);
					click.AddString("id", e.id.c_str());
					click.AddString("radio", node.id.c_str());
					note.SendWithReply(BMessenger(this), &click);
				}
			}
			updateList = true;
			updateChat |= selected == e.id;
			break;
		}
		}
	}
	display();
	if (ready && updateList)
		rows();
	if (ready && updateChat)
		showChat();
	if (ready)
		compose();
}

void Window::prompt(
    uint32 what, string title, string help, std::vector<Field> fields, string accept)
{
	BMessage m(what);
	m.AddString("id", selected.c_str());
	m.AddString("radio", node.id.c_str());
	m.AddInt32("device", device);
	new Form(this, ui->mobile, m, title, help, fields, accept);
}

void Window::menu(string title, BView* anchor, std::vector<std::pair<string, uint32>> items)
{
	auto message = [&](uint32 what) {
		BMessage m(what);
		m.AddString("forRadio", node.id.c_str());
		if (anchor == ui->info)
			m.AddString("forTarget", selected.c_str());
		return m;
	};
	if (ui->mobile) {
		auto sheet = new Kit::ActionSheet(this, title.c_str());
		for (auto& item : items)
			sheet->AddAction(item.first.c_str(), message(item.second),
			    item.second == Remove || item.second == Clear ? Kit::B_ACTION_DESTRUCTIVE
			                                                  : Kit::B_ACTION_DEFAULT);
		sheet->OpenFrom(anchor);
	} else {
		auto popup = new BPopUpMenu(title.c_str(), false, false);
		for (auto& item : items)
			popup->AddItem(new BMenuItem(item.first.c_str(), new BMessage(message(item.second))));
		popup->SetTargetForItems(this);
		popup->SetAsyncAutoDestruct(true);
		popup->Go(anchor->ConvertToScreen(anchor->Bounds().LeftBottom()), true, true, true);
	}
}

void Window::MessageReceived(BMessage* m)
{
	uint32 what = m->what;
	switch (what) {
	case RestoreScroll:
		scrollPending = false;
		if (ready && !selected.empty()) {
			if (auto bar = ui->messages->ScrollBar(B_VERTICAL)) {
				float min, max;
				bar->GetRange(&min, &max);
				auto saved = offset.find(selected);
				bar->SetValue(saved == offset.end() || saved->second < 0 ? max : saved->second);
			}
		}
		return;
	case Kit::B_MOBILE_VIEW_CHANGED:
		present(m->GetBool("mobile", false));
		return;
	case Kit::B_MOBILE_IDIOM_CHANGED:
		display();
		return;
	case B_COLORS_UPDATED:
		for (auto& icon : ui->icons)
			symbol(icon.first, icon.second);
		if (ready) {
			remember();
			rows();
			showChat();
		} else
			updateDevices();
		break;
	case B_ABOUT_REQUESTED:
		prompt(0, "airMesh",
		    "MeshCore companion for air/OS\nVersion 0.1.0 beta 2\n\n"
		    "air/OS contributors · 2026\nBluetooth support based on the Haiku Bluetooth Kit.\n"
		    "Material Design Icons by Pictogrammers.\n\ngithub.com/airos-works/airMesh");
		return;
	case kUpdate:
		events();
		return;
	case Choose: {
		int i = m->GetInt32("device", ui->devices->CurrentSelection());
		if (i >= 0 && i < int(devices.size())) {
			device = i;
			display();
			if (m->HasInt32("device"))
				PostMessage(Connect);
		}
		return;
	}
	case Select: {
		if (!ready)
			return;
		int i = ui->list->CurrentSelection();
		if (m->HasString("id"))
			choose(m->GetString("id", ""));
		else if (!ui->mobile && i >= 0 && i < int(ui->ids.size()) && ui->ids[i] != selected)
			choose(ui->ids[i]);
		return;
	}
	case Back:
		if (ui->mobile && detail) {
			remember();
			ui->body->MakeFocus(false);
			Kit::HideKeyboard();
			detail = false;
			display();
		} else if (ready) {
			ui->search->SetText("");
			query.clear();
			rows();
		}
		return;
	case Compose:
		compose();
		return;
	case Filter:
		if (query != ui->search->Text()) {
			query = ui->search->Text();
			rows();
		}
		return;
	case Find:
		ui->search->MakeFocus(true);
		return;
	case Apply:
		return;
	case B_QUIT_REQUESTED:
		break;
	default:
		if (what == Discovered || what == SearchHistory || what == Private || what == Sensors
		    || what == RemoteSensors || what == GPS || what == GPSOnce || what == GPSState
		    || what == GPSFix || what == RadioInfo || what == TargetInfo || what == Scan
		    || what == USB || what == TCP || what == Connect || what == Cancel || what == Send
		    || what == More || what == Info || what == Add || what == Refresh || what == AddPeer
		    || what == AddGroup || what == Radio || what == Rename || what == Tune || what == Power
		    || what == ClockSync || what == Advert || what == Flood || what == Nearby
		    || what == CopyKey || what == Remove || what == Favorite || what == Reset
		    || what == Share || what == Clear || what == Login || what == Command || what == Console
		    || what == Notify || what == Open) {
			try {
				action(what, m);
			} catch (const Error& e) {
				tell(e.what());
				prompt(0, "Check your entry", e.what());
			}
			return;
		}
	}
	BWindow::MessageReceived(m);
}

void Window::action(uint32 what, BMessage* m)
{
	if (m->HasString("forRadio") && node.id != m->GetString("forRadio", ""))
		return;
	if (m->HasString("forTarget") && selected != m->GetString("forTarget", ""))
		return;
	bool apply = m->GetBool("apply", false);
	auto value = [&](int i) -> string { return m->GetString("field", i, ""); };
	if (what == Cancel) {
		if (active) {
			worker.cancel();
			tell("Disconnecting…");
		}
		return;
	}
	if (!ready) {
		if (active)
			return;
		if (what == Scan || what == USB) {
			active = true;
			Endpoint ep;
			ep.kind = what == USB ? Endpoint::USB : Endpoint::BluetoothLE;
			devices.clear();
			device = -1;
			updateDevices();
			tell(what == USB ? "Looking for serial ports…" : "Scanning for Bluetooth radios…");
			display();
			worker.start(ep, true);
		} else if (what == TCP) {
			if (!apply)
				return prompt(TCP, "Connect over TCP",
				    "Use a trusted network. MeshCore TCP carries messages and channel keys without "
					"transport encryption.",
				    { { "Host", endpoint.kind == Endpoint::TCP ? endpoint.address : "" },
				        { "Port", to_string(endpoint.port) } },
				    "Connect");
			Endpoint ep { Endpoint::TCP, value(0), value(0) + ":" + value(1),
				integer(value(1), 1, 65535) };
			if (ep.address.empty())
				throw Error("Enter a hostname or IP address.");
			start(ep);
		} else if (what == Connect && device >= 0 && device < int(devices.size())) {
			auto ep = devices[device];
			if (ep.kind == Endpoint::BluetoothLE) {
				if (!apply)
					return prompt(Connect, ep.bonded ? "Reconnect radio" : "Pair radio",
					    ep.label + "\n\n"
					        + (ep.bonded ? "Leave PIN blank to use the saved bond. Enter a PIN "
					                       "only to pair again."
					                     : "Enter the six-digit PIN. WisMesh Tag BLE companion "
										   "builds default to 123456 unless changed."),
					    { { "PIN", "", true } }, ep.bonded ? "Connect" : "Pair");
				if (device != m->GetInt32("device", -1))
					return;
				if (!value(0).empty() || !ep.bonded) {
					if (value(0).size() != 6
					    || value(0).find_first_not_of("0123456789") != string::npos)
						throw Error("Enter the radio’s six-digit PIN.");
					ep.pin = integer(value(0), 0, 999999);
				}
			}
			start(ep);
		}
		return;
	}
	if (apply && node.id != m->GetString("radio", ""))
		return;
	auto it = node.targets.find(selected);
	if (what == More || what == Radio) {
		std::vector<std::pair<string, uint32>> items = { { "Radio information…", RadioInfo },
			{ "Local telemetry", Sensors }, { "Rename radio…", Rename },
			{ "Radio parameters…", Tune }, { "Transmit power…", Power }, { "Set clock", ClockSync },
			{ "Advertise…", Advert },
			{ notify ? "Mute notifications" : "Enable notifications", Notify } };
		if (node.version >= 14) {
			items.emplace_back("GPS…", GPS);
			items.emplace_back("Companion console…", Console);
		}
		items.emplace_back("Disconnect", Cancel);
		menu("Radio", ui->more, items);
	} else if (what == RadioInfo) {
		string details = node.hardware + "  ·  " + node.firmware + "\nProtocol "
		    + to_string(node.version) + "   ·   " + endpoint.label + "\n\n"
		    + decimal(node.frequency / 1000.) + " MHz   ·   " + decimal(node.bandwidth / 1000.)
		    + " kHz   ·   SF " + to_string(node.sf) + "   ·   CR 4/" + to_string(node.cr)
		    + "   ·   " + to_string(node.power) + " dBm\n" + node.stats + "\n\n"
		    + (node.battery ? to_string(node.battery) + " mV" : "Battery unavailable") + "   ·   "
		    + to_string(node.used) + " of " + to_string(node.total) + " KB used\n"
		    + "Location in adverts " + (node.location ? "enabled" : "off") + "\n";
		if (node.lat || node.lon)
			details += decimal(node.lat / 1e6, 6) + ", " + decimal(node.lon / 1e6, 6) + "\n";
		details += "\nPublic key\n" + node.id;
		prompt(0, node.name, details);
	} else if (what == GPS) {
		menu("GPS", ui->more,
		    { { "Receiver status", GPSState }, { "Acquire one fix", GPSOnce },
		        { "Last fix", GPSFix } });
	} else if (what == GPSState || what == GPSFix || what == GPSOnce) {
		string cmd = what == GPSState ? "gps" : what == GPSFix ? "gps fix" : "gps once";
		Bytes b { 66 };
		b.insert(b.end(), cmd.begin(), cmd.end());
		worker.change(b, "", false, 29);
	} else if (what == Sensors) {
		worker.change({ 39, 0, 0, 0 }, "", false, 0x8b);
	} else if (what == Notify) {
		notify = !notify;
		save();
		tell(notify ? "Notifications enabled" : "Notifications muted");
	} else if (what == Refresh) {
		tell("Refreshing radio…");
		worker.refresh();
	} else if (what == Add) {
		menu("Add", ui->add,
		    { { "Join channel…", AddGroup }, { "Create private channel…", Private },
		        { "Add contact…", AddPeer },
		        { "Heard on mesh (" + to_string(node.adverts.size()) + ")…", Discovered } });
	} else if (what == Discovered) {
		string key = m->GetString("advert", "");
		if (key.empty()) {
			if (node.adverts.empty())
				return prompt(0, "Heard on mesh",
				    "New adverts appear here when the radio requires manual approval. "
					"Automatically added contacts are in your chat list.");
			auto sheet = new Kit::ActionSheet(this, "Add from an advert");
			for (auto& pair : node.adverts) {
				BMessage item(Discovered);
				item.AddString("advert", pair.first.c_str());
				string name = text(pair.second, 100, 32) + "  ·  " + pair.first.substr(0, 12);
				sheet->AddAction(name.c_str(), item);
			}
			sheet->OpenFrom(ui->add);
			return;
		}
		if (!node.adverts.count(key))
			throw Error("This advert is no longer pending.");
		auto b = node.adverts.at(key);
		b[0] = 9;
		b.resize(144);
		worker.change(b, "Contact added");
	} else if (what == AddPeer) {
		if (!apply)
			return prompt(what, "Add contact",
			    "Use the public key from a trusted contact. Types are 1 companion, 2 repeater, 3 "
				"room server and 4 sensor.",
			    { { "Name", "" }, { "Public key", "" }, { "Type", "1" } }, "Add");
		Bytes b = contact(value(1), value(0), integer(value(2), 1, 4));
		if (node.targets.count(hex(b, 1, 32)) || node.id == hex(b, 1, 32))
			throw Error("This key is already on the radio.");
		worker.change(b, "Contact added");
	} else if (what == AddGroup || what == Private) {
		std::set<int> slots;
		for (auto& p : node.targets)
			slots.insert(p.second.slot);
		int slot = 0;
		while (slots.count(slot))
			++slot;
		if (slot >= node.slots)
			throw Error("All channel slots are in use. Leave a channel first.");
		if (!apply && what == Private)
			return prompt(what, "Create private channel",
			    "airMesh will generate a random key. Use Details → Copy channel key to share it "
				"with members.",
			    { { "Name", "" } }, "Create");
		if (!apply)
			return prompt(what, "Join channel",
			    "For Public or a #hashtag, leave the key empty. For a private channel enter its "
				"32-digit hex key. The first empty slot will be used.",
			    { { "Name", "" }, { "Key", "", true } }, "Join");
		string secret = value(1);
		if (what == Private) {
			Bytes key(16);
			if (getentropy(key.data(), key.size()) != 0)
				throw Error("Unable to generate a channel key.");
			secret = hex(key, 0, key.size());
		}
		auto b = channel(slot, value(0), secret);
		if (value(0).empty())
			throw Error("Enter a channel name.");
		for (auto& p : node.targets)
			if (p.second.key == hex(b, 34, 16))
				throw Error("Already joined with this key.");
		worker.change(b, "Channel joined");
	} else if (what == Rename) {
		if (!apply)
			return prompt(what, "Rename radio",
			    "Your name appears in adverts and channel messages.", { { "Name", node.name } },
			    "Save");
		string name = value(0);
		if (name.empty() || name.size() > 31)
			throw Error("Enter a name of 1–31 UTF-8 bytes.");
		Bytes q { 8 };
		q.insert(q.end(), name.begin(), name.end());
		worker.change(q, "Name saved");
	} else if (what == Tune) {
		if (!apply)
			return prompt(what, "Radio parameters",
			    "Match your local mesh. Changing these values can disconnect you from nearby "
				"nodes. Use permitted settings for your region.",
			    { { "MHz", decimal(node.frequency / 1000.) },
			        { "Bandwidth (kHz)", decimal(node.bandwidth / 1000.) },
			        { "Spread factor", to_string(node.sf) },
			        { "Coding rate 4/", to_string(node.cr) } },
			    "Apply");
		worker.change(
		    radio(value(0), value(1), value(2), value(3), node.repeat), "Radio parameters saved");
	} else if (what == Power) {
		if (!apply)
			return prompt(what, "Transmit power",
			    "Radio maximum " + to_string(node.maxPower)
			        + " dBm. Check your antenna and local limits.",
			    { { "dBm", to_string(node.power) } }, "Apply");
		worker.change(
		    { 12, uint8_t(integer(value(0), -9, node.maxPower)) }, "Transmit power saved");
	} else if (what == ClockSync) {
		Bytes b { 6 };
		put(b, time(nullptr));
		worker.change(b, "Clock synchronized", false);
	} else if (what == Advert) {
		menu(node.location ? "Advertise with location" : "Advertise", ui->more,
		    { { "Nearby only…", Nearby }, { "Flood mesh…", Flood } });
	} else if (what == Nearby || what == Flood) {
		if (!apply)
			return prompt(what, "Send advert",
			    string("Broadcast your name and public key ")
			        + (what == Flood ? "through the mesh." : "to nearby nodes.")
			        + (node.location ? " This radio may include your location." : ""),
			    { }, "Send");
		worker.change({ 7, uint8_t(what == Flood) }, "Advert sent", false);
	} else if (what == Console && node.version >= 14) {
		if (!apply)
			return prompt(what, "Companion console",
			    "Run a local firmware command, for example get name. Commands can change radio "
				"settings. Refresh after changes.",
			    { { "Command", "" } }, "Run");
		string cmd = value(0);
		if (cmd.size() < 2 || cmd.size() > 150)
			throw Error("Use a command between 2 and 150 bytes.");
		Bytes q { 66 };
		q.insert(q.end(), cmd.begin(), cmd.end());
		worker.change(q, "", false, 29);
	} else if (what == Open) {
		if (node.id == m->GetString("radio", "")) {
			Activate();
			choose(m->GetString("id", ""));
			rows();
		}
	} else if (it != node.targets.end()) {
		auto& t = it->second;
		if (apply && selected != m->GetString("id", ""))
			return;
		if (what == Send || what == Command) {
			if (sending || (what == Send && !ui->send->IsEnabled()))
				return;
			if (what == Command && !apply)
				return prompt(what, "Remote command",
				    "Send a command to " + t.name + " over the mesh.", { { "Command", "" } },
				    "Send");
			string body = what == Send ? ui->body->Text() : value(0);
			node.message(t, body, time(nullptr), what == Command);
			historyQuery.clear();
			sending = true;
			pending = what == Send ? t.id : "";
			pendingBody = body;
			compose();
			worker.send(t.id, body, what == Command);
		} else if (what == Info) {
			std::vector<std::pair<string, uint32>> items = { { "Information…", TargetInfo },
				{ historyQuery.empty() ? "Find messages…" : "Show all messages", SearchHistory } };
			if (!t.group())
				items.emplace_back("Request telemetry", RemoteSensors);
			if (!t.group()) {
				items.emplace_back(
				    t.favorite() ? "Remove from favorites" : "Mark favorite", Favorite);
				items.emplace_back("Reset path", Reset);
				items.emplace_back("Share nearby…", Share);
				if (t.type != 1) {
					items.emplace_back("Log in…", Login);
					items.emplace_back("Send command…", Command);
				}
			}
			items.emplace_back(t.group() ? "Copy channel key…" : "Copy public key", CopyKey);
			items.emplace_back("Clear local history…", Clear);
			items.emplace_back(t.group() ? "Leave channel…" : "Remove contact…", Remove);
			menu(t.name, ui->info, items);
		} else if (what == SearchHistory) {
			if (!apply && historyQuery.empty())
				return prompt(what, "Find messages", "Search local history in " + t.name + ".",
				    { { "Find", "" } }, "Search");
			remember();
			historyQuery = apply ? value(0) : "";
			offset[selected] = -1;
			showChat();
		} else if (what == RemoteSensors && !t.group()) {
			auto b = unhex(t.id, 32);
			b.insert(b.begin(), { 39, 0, 0, 0 });
			worker.change(b, "Telemetry requested. The node must allow access.", false, 6);
		} else if (what == TargetInfo) {
			string help = kind(t);
			if (!t.group()) {
				auto& b = t.record;
				help += "\nLast advert  " + date(read(b, 132)) + "\nRoute  "
				    + (b[35] == 255 ? "Flood" : to_string(b[35] & 63) + " hops");
				int32_t lat = read(b, 136), lon = read(b, 140);
				if (lat || lon)
					help += "\nLocation  " + decimal(lat / 1e6, 6) + ", " + decimal(lon / 1e6, 6);
				help += "\n\nPublic key\n" + t.id;
			} else
				help += "\n\nMessages can be read by anyone who has the channel key.";
			prompt(0, t.name, help);
		} else if (what == CopyKey) {
			if (t.group() && !apply)
				return prompt(what, "Copy secret key",
				    "Other apps can read the clipboard. Only share this key with intended members.",
				    { }, "Copy");
			string key = t.group() ? t.key : t.id;
			if (be_clipboard->Lock()) {
				be_clipboard->Clear();
				be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, key.data(), key.size());
				be_clipboard->Commit();
				be_clipboard->Unlock();
				tell("Key copied");
			}
		} else if (what == Clear) {
			if (!apply)
				return prompt(what, "Clear history",
				    "Permanently remove local messages for " + t.name + "?", { }, "Clear");
			worker.clear(selected);
		} else if (what == Favorite && !t.group()) {
			auto b = t.record;
			b[0] = 9;
			b[34] ^= 1;
			b.resize(144);
			worker.change(b, "Favorites updated");
		} else if (what == Remove) {
			if (!apply)
				return prompt(what, "Remove from radio",
				    "Remove " + t.name
				        + " from the radio? Local history is kept. Save the key first if you want "
				          "to add it again.",
				    { }, "Remove");
			if (t.group())
				worker.change(channel(t.slot, "", ""), "Channel removed");
			else {
				auto b = unhex(t.id, 32);
				b.insert(b.begin(), 15);
				worker.change(b, "Contact removed");
			}
		} else if (!t.group() && (what == Reset || what == Share || what == Login)) {
			auto b = unhex(t.id, 32);
			if (what == Share && !apply)
				return prompt(what, "Share contact",
				    "Broadcast " + t.name + "’s advert to nearby nodes?", { }, "Share");
			if (what == Login) {
				if (!apply)
					return prompt(what, "Log in to " + t.name,
					    "Use the password supplied by the node operator.",
					    { { "Password", "", true } }, "Log in");
				auto password = value(0);
				if (password.size() > 63)
					throw Error("Use a password of at most 63 bytes.");
				b.insert(b.end(), password.begin(), password.end());
			}
			b.insert(b.begin(), what == Login ? 26 : what == Share ? 16 : 13);
			worker.change(b,
			    what == Login       ? "Login requested"
			        : what == Share ? "Contact shared"
			                        : "Path reset",
			    what == Reset, what == Login ? 6 : 0);
		}
	}
}
}

int main()
{
	signal(SIGPIPE, SIG_IGN);
	BApplication app(signature);
	(new Window)->Show();
	app.Run();
	return 0;
}

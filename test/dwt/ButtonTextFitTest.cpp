// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
// Buttons DC++ draws itself (dark and custom palettes) must show the whole caption at the size
// Windows asks for, with or without an icon.
#include <dwt/Application.h>
#include <dwt/widgets/Window.h>
#include <dwt/widgets/Button.h>
#include <dwt/resources/Bitmap.h>
#include <dwt/resources/Icon.h>
#include <dwt/CanvasClasses.h>

#include <cstdio>
#include <stdexcept>

#include "../../dwt/src/widgets/AppearanceDraw.h"

namespace {
void check(bool condition, const char* message) {
	if(!condition) throw std::runtime_error(message);
}

dwt::IconPtr makeIcon(int size) {
	BITMAPINFO format { };
	format.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	format.bmiHeader.biWidth = size;
	format.bmiHeader.biHeight = -size;
	format.bmiHeader.biPlanes = 1;
	format.bmiHeader.biBitCount = 32;
	DWORD* pixels = nullptr;
	dwt::Bitmap color(::CreateDIBSection(nullptr, &format, DIB_RGB_COLORS,
		reinterpret_cast<void**>(&pixels), nullptr, 0));
	check(color.handle() != nullptr, "CreateDIBSection");
	for(int i = 0; i < size * size; ++i) pixels[i] = 0xff804020;
	std::vector<BYTE> mask(((size + 15) / 16) * 2 * size, 0);
	dwt::Bitmap mono(::CreateBitmap(size, size, 1, 1, mask.data()));
	ICONINFO info { };
	info.fIcon = TRUE;
	info.hbmColor = color.handle();
	info.hbmMask = mono.handle();
	auto icon = ::CreateIconIndirect(&info);
	check(icon != nullptr, "CreateIconIndirect");
	return new dwt::Icon(icon);
}
}

int dwtMain(dwt::Application& app) {
	auto window = new dwt::Window();
	auto seed = dwt::Window::Seed();
	seed.style &= ~WS_VISIBLE;
	window->create(seed);
	int result = 0;
	try {
		auto& appearance = app.getAppearance();
		const dwt::Appearance::Palette palette {
			RGB(32, 32, 32), RGB(45, 45, 45), RGB(230, 230, 230),
			RGB(140, 140, 140), RGB(80, 80, 80), RGB(0, 120, 215), RGB(255, 255, 255)
		};
		appearance.configure(dwt::Appearance::Mode::Dark, palette);
		check(appearance.isManual(), "Dark mode is not drawn by DC++ in this test");

		const TCHAR* captions[] = { _T("&Open the Experimental window"), _T("OK"), _T("Manage &groups"),
			_T("A rather long caption for a button, to be measured") };
		for(bool withIcon : { false, true }) {
			for(auto caption : captions) {
				auto button = window->addChild(dwt::Button::Seed(caption));
				if(withIcon) button->setImage(makeIcon(button->scale(16)));
				const auto size = button->getPreferredSize();
				button->resize(dwt::Rectangle(0, 0, size.x, size.y));
				const auto layout = dwt::appearance_detail::layoutButtonContent(*button, dwt::Rectangle(0, 0, size.x, size.y));
				dwt::UpdateCanvas canvas(button);
				auto selectFont = canvas.select(*button->getFont());
				RECT measured = { 0, 0, 0, 0 };
				const auto text = button->getText();
				::DrawText(canvas.handle(), text.c_str(), static_cast<int>(text.size()), &measured, DT_CALCRECT | DT_SINGLELINE);
				SIZE ideal = { 0, 0 };
				button->sendMessage(BCM_GETIDEALSIZE, 0, reinterpret_cast<LPARAM>(&ideal));
				std::printf("%ls (icon %d): Windows %ld, preferred %ldx%ld, text %ld, room %ld\n", caption, withIcon,
					ideal.cx, size.x, size.y, measured.right - measured.left, layout.text.width());
				check(size.x >= ideal.cx, "A button DC++ draws asked for less room than Windows");
				// A button laid out before the theme turned dark has the size Windows asked for.
				const auto native = dwt::appearance_detail::layoutButtonContent(*button, dwt::Rectangle(0, 0, ideal.cx, ideal.cy));
				check(native.text.width() >= measured.right - measured.left,
					"A button DC++ draws cuts its caption at the size Windows asked for");
				check(layout.text.width() >= measured.right - measured.left,
					"A button DC++ draws cuts its caption at the size it asked for");
				if(withIcon) {
					check(layout.image.width() > 0 && layout.image.right() <= layout.text.left(),
						"The icon of a button DC++ draws overlaps its caption");
				}
			}
		}
		// Where Windows draws the buttons, they keep the size Windows asks for.
		appearance.configure(dwt::Appearance::Mode::Light, palette);
		check(!appearance.isManual(), "Light mode is drawn by DC++ in this test");
		for(auto caption : captions) {
			auto button = window->addChild(dwt::Button::Seed(caption));
			button->setImage(makeIcon(button->scale(16)));
			SIZE ideal = { 0, 0 };
			button->sendMessage(BCM_GETIDEALSIZE, 0, reinterpret_cast<LPARAM>(&ideal));
			const auto size = button->getPreferredSize();
			check(size.x == ideal.cx && size.y == ideal.cy, "A button Windows draws no longer asks for the size Windows gives");
		}
		std::puts("Buttons DC++ draws show their whole caption at their preferred size.");
	} catch(const std::exception& e) {
		std::fprintf(stderr, "%s\n", e.what());
		result = 1;
	}
	window->close();
	return result;
}

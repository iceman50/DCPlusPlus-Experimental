// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
// A timer set without an id and timers set with small ids of their own, on the same window, all keep
// running: an id handed out automatically is never one a caller chooses. MainWindow sets its status
// timer without an id and its save and country database timers with ids 1 and 2.
#include <dwt/widgets/Window.h>
#include <cstdio>
#include <stdexcept>

namespace {

void check(bool condition, const char* message) {
	if(!condition) throw std::runtime_error(message);
}

}

int dwtMain(dwt::Application& app) {
	try {
		auto window = new dwt::Window();
		window->create(dwt::Window::Seed(L"Timer ids"));

		int automatic = 0, first = 0, second = 0;
		const auto automaticId = window->setTimer([&] { ++automatic; return true; }, 20);
		window->setTimer([&] { ++first; return true; }, 20, 1);
		window->setTimer([&] { ++second; return true; }, 20, 2);
		check(automaticId != 1 && automaticId != 2, "A timer set without an id got an id a caller chooses");

		const auto end = ::GetTickCount64() + 1000;
		while(::GetTickCount64() < end && (automatic < 3 || first < 3 || second < 3)) {
			while(app.dispatch()) { }
			::MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
		}
		check(automatic >= 3, "A timer set without an id stopped when timers with their own ids were set");
		check(first >= 3 && second >= 3, "A timer with its own id did not run");

		window->close();
		while(app.dispatch()) { }
		std::puts("Timer id test passed");
		return 0;
	} catch(const std::exception& e) {
		std::fprintf(stderr, "%s\n", e.what());
		return 1;
	}
}

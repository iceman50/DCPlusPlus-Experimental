// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
// The shared folders of a favorite hub's share profile: virtual names are one folder however
// their letters are cased, and a virtual folder only some of whose folders are in the profile
// (so that the hub doesn't share it) says how many it has.
#include "stdafx.h"
#include <win32/SingleInstance.h>
#include <win32/util/UiServices.h>
#include <win32/util/ControlSeeds.h>
#include <win32/util/IconManager.h>
#define private public
#define protected public
#include <dcpp/share/ShareManager.h>
#include <win32/frames/favorites/FavHubProperties.h>
#undef protected
#undef private
#include <dcpp/bbs/BBSManager.h>
#include <dcpp/connection/http/HttpManager.h>
#include <dcpp/core/io/File.h>
#include <dcpp/core/localization/ResourceManager.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/hash/HashManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/plugins/PluginManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dwt/Application.h>
#include <dwt/widgets/Window.h>
#include <cstdio>
#include <map>
#include <stdexcept>

const UINT SingleInstance::WMU_WHERE_ARE_YOU = WM_APP + 183;

namespace {

void check(bool value, const char* message) {
	if(!value) throw std::runtime_error(message);
}

}

int dwtMain(dwt::Application& app) {
	try {
		wchar_t cwd[32768];
		check(GetCurrentDirectoryW(std::size(cwd), cwd) != 0, "Cannot find test workspace");
		const auto directory = Text::fromT(cwd) + "\\build\\favhub-properties-test\\";
		Util::PathsMap paths;
		for(int path = 0; path < Util::PATH_LAST; ++path)
			paths[static_cast<Util::Paths>(path)] = directory;
		Util::initialize(paths);
		File::ensureDirectory(directory);
		File::deleteFile(directory + "Favorites.xml");
		ResourceManager::newInstance();
		SettingsManager::newInstance();
		LogManager::newInstance();
		TimerManager::newInstance();
		PluginManager::newInstance();
		HashManager::newInstance();
		SearchManager::newInstance();
		ClientManager::newInstance();
		UploadManager::newInstance();
		QueueManager::newInstance();
		ShareManager::newInstance();
		BBSManager::newInstance();
		HttpManager::newInstance();
		FavoriteManager::newInstance();
		IconManager::initialize();
		UiServices::initFont();
		ControlSeeds::init();

		// Folders are only listed here, never scanned.
		const string movies = "C:\\Shares\\Movies\\", moreMovies = "D:\\More\\Movies\\", music = "C:\\Shares\\Music\\";
		auto sm = ShareManager::getInstance();
		sm->shares[movies] = "Movies";
		sm->shares[moreMovies] = "movies";
		sm->shares[music] = "Music";

		FavoriteHubEntry added;
		added.setServer("adc://profile.invalid:1511");
		added.setShareDirectories({ movies, music });
		FavoriteManager::getInstance()->addFavorite(added);
		auto entry = FavoriteManager::getInstance()->getFavoriteHubEntry("adc://profile.invalid:1511");
		check(entry, "The favorite hub was not added");

		auto window = new dwt::Window();
		dwt::Window::Seed seed;
		seed.caption = L"Favorite hub properties test";
		seed.location = dwt::Rectangle(-32000, -32000, 620, 300);
		window->create(seed);

		std::map<tstring, bool> folders;
		bool inspected = false;
		FavHubProperties dialog(window, entry);
		window->callAsync([&] {
			for(const auto& item: dialog.shareFolderPaths) {
				folders[dialog.shareFolders->getText(item.first)] = dialog.shareFolders->getChecked(item.first);
			}
			inspected = true;
			dialog.endDialog(IDCANCEL);
		});
		dialog.run();
		check(inspected, "The dialog did not open");
		for(const auto& folder: folders) {
			std::fwprintf(stderr, L"%ls: %ls\n", folder.first.c_str(), folder.second ? L"checked" : L"unchecked");
		}
		check(folders.size() == 2, "Virtual names that differ only in case are listed apart");
		check(folders.count(_T("Music")) && folders[_T("Music")], "A virtual folder in the profile is not checked");
		check(folders.count(_T("Movies (1 of 2 folders)")) && !folders[_T("Movies (1 of 2 folders)")],
			"A virtual folder partly in the profile does not say how many of its folders are");
		check(entry->getShareDirectories() == std::set<string>({ movies, music }), "Canceling changed the profile");

		DestroyWindow(window->handle());

		FavoriteManager::getInstance()->shutdown();
		FavoriteManager::deleteInstance();
		HttpManager::getInstance()->shutdown();
		HttpManager::deleteInstance();
		BBSManager::deleteInstance();
		ShareManager::deleteInstance();
		QueueManager::deleteInstance();
		UploadManager::deleteInstance();
		ClientManager::deleteInstance();
		SearchManager::deleteInstance();
		HashManager::getInstance()->shutdown();
		HashManager::deleteInstance();
		PluginManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
		ResourceManager::deleteInstance();
		std::puts("A share profile's folders are grouped by virtual name and partly included ones say so.");
		return 0;
	} catch(const std::exception& e) {
		std::fprintf(stderr, "%s\n", e.what());
		return 1;
	}
}

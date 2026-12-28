/*
Pro-Files
Copyright (C) 2026 akaDAD

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

// alpha 00.00.01 - Build check and duplicate test
//
// This first build has no dock yet. It adds one Tools menu item that proves
// the two things the rest of Pro-Files depends on:
//   1. A Scene Collection can be duplicated (OBS has no API call for this).
//   2. A Profile can be duplicated and OBS returned to the original.

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <plugin-support.h>

#include <QMainWindow>
#include <QMessageBox>
#include <QString>

#include <string>
#include <vector>

#define PRO_FILES_VERSION "alpha 00.00.01"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

namespace {

std::string takeString(char *raw)
{
	std::string out = raw ? raw : "";
	bfree(raw);
	return out;
}

std::vector<std::string> takeList(char **raw)
{
	std::vector<std::string> out;
	if (raw) {
		for (char **item = raw; *item; item++)
			out.emplace_back(*item);
		bfree(raw);
	}
	return out;
}

bool contains(const std::vector<std::string> &list, const std::string &name)
{
	for (const auto &item : list)
		if (item == name)
			return true;
	return false;
}

// "Pro-Files Test", then "Pro-Files Test 2", "Pro-Files Test 3"...
std::string unusedName(const std::string &base, const std::vector<std::string> &taken)
{
	if (!contains(taken, base))
		return base;
	for (int n = 2; n < 1000; n++) {
		std::string candidate = base + " " + std::to_string(n);
		if (!contains(taken, candidate))
			return candidate;
	}
	return base + " copy";
}

// OBS keeps Scene Collections in <config>/basic/scenes and Profiles in
// <config>/basic/profiles/<folder>.
std::string scenesFolder()
{
	std::string profilePath = takeString(obs_frontend_get_current_profile_path());
	for (auto &c : profilePath)
		if (c == '\\')
			c = '/';
	while (!profilePath.empty() && profilePath.back() == '/')
		profilePath.pop_back();

	size_t cut = profilePath.rfind('/'); // drop the profile's own folder
	if (cut == std::string::npos)
		return "";
	profilePath.erase(cut);
	cut = profilePath.rfind('/'); // drop "profiles"
	if (cut == std::string::npos)
		return "";
	profilePath.erase(cut);
	return profilePath + "/scenes";
}

// Finds the .json file of a Scene Collection by the name stored inside it.
std::string sceneCollectionFile(const std::string &folder, const std::string &name)
{
	std::string found;
	std::string pattern = folder + "/*.json";
	os_glob_t *glob = nullptr;

	if (os_glob(pattern.c_str(), 0, &glob) != 0 || !glob)
		return found;

	for (size_t i = 0; i < glob->gl_pathc && found.empty(); i++) {
		const char *path = glob->gl_pathv[i].path;
		if (glob->gl_pathv[i].directory)
			continue;

		obs_data_t *data = obs_data_create_from_json_file_safe(path, "bak");
		if (!data)
			continue;
		if (name == obs_data_get_string(data, "name"))
			found = path;
		obs_data_release(data);
	}

	os_globfree(glob);
	return found;
}

size_t sourceCount(const std::string &file)
{
	size_t count = 0;
	obs_data_t *data = obs_data_create_from_json_file_safe(file.c_str(), "bak");
	if (!data)
		return 0;
	obs_data_array_t *sources = obs_data_get_array(data, "sources");
	if (sources) {
		count = obs_data_array_count(sources);
		obs_data_array_release(sources);
	}
	obs_data_release(data);
	return count;
}

// Fills the copy's file with the original's contents, the same way OBS does
// for its own Duplicate menu item: new name, new id for every source.
bool copyCollectionFile(const std::string &fromFile, const std::string &toFile, const std::string &newName)
{
	obs_data_t *data = obs_data_create_from_json_file_safe(fromFile.c_str(), "bak");
	if (!data)
		return false;

	obs_data_set_string(data, "name", newName.c_str());

	obs_data_array_t *sources = obs_data_get_array(data, "sources");
	if (sources) {
		size_t count = obs_data_array_count(sources);
		for (size_t i = 0; i < count; i++) {
			obs_data_t *source = obs_data_array_item(sources, i);
			char *uuid = os_generate_uuid();
			obs_data_set_string(source, "uuid", uuid);
			bfree(uuid);
			obs_data_release(source);
		}
		obs_data_array_release(sources);
	}

	bool saved = obs_data_save_json_safe(data, toFile.c_str(), "tmp", "bak");
	obs_data_release(data);
	return saved;
}

struct StepResult {
	bool pass = false;
	std::string detail;
};

StepResult testSceneCollectionDuplicate(std::string &madeName)
{
	StepResult result;

	const std::string original = takeString(obs_frontend_get_current_scene_collection());
	const std::string folder = scenesFolder();
	madeName = unusedName("Pro-Files Test", takeList(obs_frontend_get_scene_collections()));

	// Save first, so the file on disk matches what is on screen.
	obs_frontend_save();

	// Ask OBS for a new blank Scene Collection (this also switches to it),
	// then go straight back to the original.
	if (!obs_frontend_add_scene_collection(madeName.c_str())) {
		result.detail = "OBS refused to create a new Scene Collection.";
		return result;
	}
	obs_frontend_set_current_scene_collection(original.c_str());

	const std::string backOn = takeString(obs_frontend_get_current_scene_collection());
	if (backOn != original) {
		result.detail = "OBS did not switch back to \"" + original + "\". It is on \"" + backOn + "\".";
		return result;
	}

	const std::string fromFile = sceneCollectionFile(folder, original);
	const std::string toFile = sceneCollectionFile(folder, madeName);
	if (fromFile.empty() || toFile.empty()) {
		result.detail = "Could not find the Scene Collection files in: " + folder;
		return result;
	}

	if (!copyCollectionFile(fromFile, toFile, madeName)) {
		result.detail = "Could not write the copy's file.";
		return result;
	}

	const size_t want = sourceCount(fromFile);
	const size_t got = sourceCount(toFile);
	if (!contains(takeList(obs_frontend_get_scene_collections()), madeName)) {
		result.detail = "The copy is not in OBS's Scene Collection list.";
		return result;
	}
	if (want != got) {
		result.detail = "The copy has " + std::to_string(got) + " sources, the original has " +
				std::to_string(want) + ".";
		return result;
	}

	result.pass = true;
	result.detail = "Made \"" + madeName + "\" from \"" + original + "\" (" + std::to_string(got) + " sources).";
	return result;
}

StepResult testProfileDuplicate(std::string &madeName)
{
	StepResult result;

	const std::string original = takeString(obs_frontend_get_current_profile());
	madeName = unusedName("Pro-Files Test", takeList(obs_frontend_get_profiles()));

	// OBS can only duplicate the Profile that is loaded right now.
	obs_frontend_duplicate_profile(madeName.c_str());

	if (!contains(takeList(obs_frontend_get_profiles()), madeName)) {
		result.detail = "The copy is not in OBS's Profile list.";
		return result;
	}

	obs_frontend_set_current_profile(original.c_str());

	const std::string backOn = takeString(obs_frontend_get_current_profile());
	if (backOn != original) {
		result.detail = "OBS did not switch back to \"" + original + "\". It is on \"" + backOn + "\".";
		return result;
	}

	result.pass = true;
	result.detail = "Made \"" + madeName + "\" from \"" + original + "\".";
	return result;
}

void runDuplicateTest(void *)
{
	QMainWindow *window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	const QString title = QStringLiteral("Pro-Files " PRO_FILES_VERSION);

	if (obs_frontend_streaming_active() || obs_frontend_recording_active() || obs_frontend_replay_buffer_active() ||
	    obs_frontend_virtualcam_active()) {
		QMessageBox::warning(
			window, title,
			QStringLiteral(
				"Stop streaming, recording, the replay buffer and the virtual camera, then run the test again."));
		return;
	}

	const QMessageBox::StandardButton answer = QMessageBox::question(
		window, title,
		QStringLiteral(
			"This test makes one copy of the current Scene Collection and one copy of the current Profile, "
			"both named \"Pro-Files Test\". OBS will switch a few times while it runs.\n\nRun the test?"));
	if (answer != QMessageBox::Yes)
		return;

	std::string collectionName;
	std::string profileName;
	const StepResult collection = testSceneCollectionDuplicate(collectionName);
	const StepResult profile = testProfileDuplicate(profileName);

	obs_log(LOG_INFO, "duplicate test: scene collection %s (%s)", collection.pass ? "PASS" : "FAIL",
		collection.detail.c_str());
	obs_log(LOG_INFO, "duplicate test: profile %s (%s)", profile.pass ? "PASS" : "FAIL", profile.detail.c_str());

	QString report;
	report += QStringLiteral("Scene Collection duplicate: %1\n%2\n\n")
			  .arg(collection.pass ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
			       QString::fromUtf8(collection.detail.c_str()));
	report += QStringLiteral("Profile duplicate: %1\n%2\n\n")
			  .arg(profile.pass ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
			       QString::fromUtf8(profile.detail.c_str()));
	report += QStringLiteral(
		"Next: open the Scene Collection menu, switch to the copy and check that every scene and "
		"source is there. Then switch back and delete both copies from OBS's menus.");

	QMessageBox::information(window, title, report);
}

} // namespace

bool obs_module_load(void)
{
	obs_frontend_add_tools_menu_item("Pro-Files: Run Duplicate Test", runDuplicateTest, nullptr);
	obs_log(LOG_INFO, "plugin loaded successfully (%s, build %s)", PRO_FILES_VERSION, PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_log(LOG_INFO, "plugin unloaded");
}

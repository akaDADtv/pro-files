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

// alpha 00.00.02 - Dock, Settings, lock rules
//
// Pro-Files locks one OBS Profile and one Scene Collection together as a
// "Set". The dock shows one button (card) per Set. Settings, opened with the
// gear, is where Sets are made and where Profiles and Scene Collections are
// duplicated.

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <plugin-support.h>

#include <QApplication>
#include <QComboBox>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFile>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#define PRO_FILES_VERSION "alpha 00.00.02"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

namespace {

// ---------------------------------------------------------------- look

const QColor kBg(0x0e, 0x10, 0x14);
const QColor kCard(0x18, 0x1c, 0x23);
const QColor kCardBorder(0x2a, 0x31, 0x3c);
const QColor kText(0xe8, 0xed, 0xf2);
const QColor kMuted(0x9a, 0xa6, 0xb4);
const QColor kFaint(0x6f, 0x7b, 0x8a);
const QColor kBlue(0x2e, 0x9b, 0xff);
const QColor kRed(0xff, 0x45, 0x3a);
const QColor kTeal(0x14, 0xd9, 0xc4);

// One accent per Set, in this order, repeating. Red, yellow and amber are
// never card colors: they are saved for missing items and alerts.
QColor accentFor(int index)
{
	static const QColor accents[] = {QColor(0x14, 0xd9, 0xc4), QColor(0x2e, 0x9b, 0xff), QColor(0x3d, 0xff, 0x7a),
					 QColor(0xa7, 0x8b, 0xfa), QColor(0xff, 0x6b, 0xd6)};
	return accents[index % 5];
}

QColor blend(const QColor &base, const QColor &over, double amount)
{
	return QColor(static_cast<int>(base.red() + (over.red() - base.red()) * amount),
		      static_cast<int>(base.green() + (over.green() - base.green()) * amount),
		      static_cast<int>(base.blue() + (over.blue() - base.blue()) * amount));
}

QFont headingFont(int pixelSize)
{
	QFont font;
	font.setFamilies(
		{QStringLiteral("Roboto Condensed"), QStringLiteral("Arial Narrow"), QStringLiteral("Segoe UI")});
	font.setPixelSize(pixelSize);
	font.setBold(true);
	return font;
}

QFont textFont(int pixelSize)
{
	QFont font;
	font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});
	font.setPixelSize(pixelSize);
	return font;
}

// The one easing used everywhere: cubic-bezier(.2,.8,.2,1).
QEasingCurve easing()
{
	QEasingCurve curve(QEasingCurve::BezierSpline);
	curve.addCubicBezierSegment(QPointF(0.2, 0.8), QPointF(0.2, 1.0), QPointF(1.0, 1.0));
	return curve;
}

// Respects the Windows "Show animations" setting.
bool motionOn()
{
#ifdef _WIN32
	BOOL on = TRUE;
	if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0))
		return on != FALSE;
#endif
	return true;
}

template<typename T> int count(const T &list)
{
	return static_cast<int>(list.size());
}

QString ellipsis()
{
	return QString(QChar(0x2026));
}

// ---------------------------------------------------------------- OBS helpers

QString takeString(char *raw)
{
	QString out = QString::fromUtf8(raw ? raw : "");
	bfree(raw);
	return out;
}

QStringList takeList(char **raw)
{
	QStringList out;
	if (raw) {
		for (char **item = raw; *item; item++)
			out << QString::fromUtf8(*item);
		bfree(raw);
	}
	return out;
}

QStringList allProfiles()
{
	return takeList(obs_frontend_get_profiles());
}

QStringList allCollections()
{
	return takeList(obs_frontend_get_scene_collections());
}

QString currentProfile()
{
	return takeString(obs_frontend_get_current_profile());
}

QString currentCollection()
{
	return takeString(obs_frontend_get_current_scene_collection());
}

bool liveNow()
{
	return obs_frontend_streaming_active() || obs_frontend_recording_active() ||
	       obs_frontend_replay_buffer_active() || obs_frontend_virtualcam_active();
}

QWidget *mainWindow()
{
	return static_cast<QMainWindow *>(obs_frontend_get_main_window());
}

bool nameTaken(const QStringList &list, const QString &name)
{
	for (const QString &item : list)
		if (item.compare(name, Qt::CaseInsensitive) == 0)
			return true;
	return false;
}

// OBS keeps Scene Collections in <config>/basic/scenes and Profiles in
// <config>/basic/profiles/<folder>.
std::string scenesFolder()
{
	char *raw = obs_frontend_get_current_profile_path();
	std::string path = raw ? raw : "";
	bfree(raw);

	for (auto &c : path)
		if (c == '\\')
			c = '/';
	while (!path.empty() && path.back() == '/')
		path.pop_back();

	size_t cut = path.rfind('/'); // drop the profile's own folder
	if (cut == std::string::npos)
		return "";
	path.erase(cut);
	cut = path.rfind('/'); // drop "profiles"
	if (cut == std::string::npos)
		return "";
	path.erase(cut);
	return path + "/scenes";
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
	size_t total = 0;
	obs_data_t *data = obs_data_create_from_json_file_safe(file.c_str(), "bak");
	if (!data)
		return 0;
	obs_data_array_t *sources = obs_data_get_array(data, "sources");
	if (sources) {
		total = obs_data_array_count(sources);
		obs_data_array_release(sources);
	}
	obs_data_release(data);
	return total;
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
		size_t total = obs_data_array_count(sources);
		for (size_t i = 0; i < total; i++) {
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

// ---------------------------------------------------------------- state

struct SetItem {
	QString name;
	QString profile; // empty = None
	QString scenes;  // empty = None
};

struct State {
	QList<SetItem> sets;
	QStringList knownProfiles;
	QStringList knownCollections;
	bool busy = false;   // true while Pro-Files itself is switching or duplicating
	bool loaded = false; // true once OBS has finished loading
};

State g;

void refreshUi(); // defined after the dock classes

QString configFile()
{
	return takeString(obs_module_config_path("sets.json"));
}

void saveSets()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}

	QJsonArray list;
	for (const SetItem &item : g.sets) {
		QJsonObject entry;
		entry.insert(QStringLiteral("name"), item.name);
		entry.insert(QStringLiteral("profile"), item.profile);
		entry.insert(QStringLiteral("scenes"), item.scenes);
		list.append(entry);
	}
	QJsonObject root;
	root.insert(QStringLiteral("version"), 1);
	root.insert(QStringLiteral("sets"), list);

	QSaveFile file(configFile());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(root).toJson());
		file.commit();
	}
}

void loadSets()
{
	QFile file(configFile());
	if (!file.open(QIODevice::ReadOnly))
		return;
	const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
	const QJsonArray list = root.value(QStringLiteral("sets")).toArray();
	g.sets.clear();
	for (const QJsonValue &value : list) {
		const QJsonObject entry = value.toObject();
		SetItem item;
		item.name = entry.value(QStringLiteral("name")).toString();
		item.profile = entry.value(QStringLiteral("profile")).toString();
		item.scenes = entry.value(QStringLiteral("scenes")).toString();
		if (!item.name.isEmpty())
			g.sets.append(item);
	}
}

int setUsingProfile(const QString &profile, int except)
{
	for (int i = 0; i < count(g.sets); i++)
		if (i != except && g.sets[i].profile == profile)
			return i;
	return -1;
}

int setUsingScenes(const QString &scenes, int except)
{
	for (int i = 0; i < count(g.sets); i++)
		if (i != except && g.sets[i].scenes == scenes)
			return i;
	return -1;
}

QString nextSetName()
{
	QStringList names;
	for (const SetItem &item : g.sets)
		names << item.name;
	for (int n = 1; n < 10000; n++) {
		const QString candidate = QStringLiteral("Set %1").arg(n);
		if (!nameTaken(names, candidate))
			return candidate;
	}
	return QStringLiteral("Set");
}

// ---------------------------------------------------------------- switching

// Loads a Set: saves what is on screen first, then switches whichever
// halves the Set has.
void loadSet(int index)
{
	if (index < 0 || index >= count(g.sets) || liveNow())
		return;
	const SetItem item = g.sets[index];

	g.busy = true;
	obs_frontend_save();
	if (!item.profile.isEmpty() && item.profile != currentProfile())
		obs_frontend_set_current_profile(item.profile.toUtf8().constData());
	if (!item.scenes.isEmpty() && item.scenes != currentCollection())
		obs_frontend_set_current_scene_collection(item.scenes.toUtf8().constData());
	g.busy = false;
	refreshUi();
}

// Keeps the lock when the streamer uses OBS's own menus: if the Profile or
// Scene Collection just picked belongs to a Set, load the other half too.
void applyLock(bool profileChanged)
{
	if (g.busy || !g.loaded || liveNow())
		return;

	const QString profile = currentProfile();
	const QString scenes = currentCollection();

	for (const SetItem &item : g.sets) {
		if (item.profile.isEmpty() || item.scenes.isEmpty())
			continue; // a Set with None locks nothing

		if (profileChanged && item.profile == profile && item.scenes != scenes) {
			if (!allCollections().contains(item.scenes))
				break;
			g.busy = true;
			obs_frontend_save();
			obs_frontend_set_current_scene_collection(item.scenes.toUtf8().constData());
			g.busy = false;
			break;
		}
		if (!profileChanged && item.scenes == scenes && item.profile != profile) {
			if (!allProfiles().contains(item.profile))
				break;
			g.busy = true;
			obs_frontend_set_current_profile(item.profile.toUtf8().constData());
			g.busy = false;
			break;
		}
	}
	refreshUi();
}

void warnNewProfile(const QString &profile)
{
	const QString scenes = currentCollection();
	QMessageBox::warning(mainWindow(), QStringLiteral("Pro-Files"),
			     QStringLiteral("The new Profile \"%1\" is still using the Scene Collection \"%2\".\n\n"
					    "Any change you make to your scenes now will change \"%2\".\n\n"
					    "To give this Profile its own scenes, open Pro-Files Settings, duplicate a "
					    "Scene Collection, and pick both in a Set.")
				     .arg(profile, scenes));
}

// Compares OBS's lists with what Pro-Files last saw, so Sets follow renames
// and a new Profile made in OBS's menu gets its warning.
void syncLists(bool announce)
{
	const QStringList profiles = allProfiles();
	const QStringList collections = allCollections();

	auto difference = [](const QStringList &from, const QStringList &other) {
		QStringList out;
		for (const QString &item : from)
			if (!other.contains(item))
				out << item;
		return out;
	};

	const QStringList removedProfiles = difference(g.knownProfiles, profiles);
	const QStringList addedProfiles = difference(profiles, g.knownProfiles);
	const QStringList removedCollections = difference(g.knownCollections, collections);
	const QStringList addedCollections = difference(collections, g.knownCollections);

	bool changed = false;
	if (removedProfiles.size() == 1 && addedProfiles.size() == 1) {
		for (SetItem &item : g.sets)
			if (item.profile == removedProfiles[0]) {
				item.profile = addedProfiles[0];
				changed = true;
			}
	}
	if (removedCollections.size() == 1 && addedCollections.size() == 1) {
		for (SetItem &item : g.sets)
			if (item.scenes == removedCollections[0]) {
				item.scenes = addedCollections[0];
				changed = true;
			}
	}

	QString newProfile;
	if (announce && removedProfiles.isEmpty() && addedProfiles.size() == 1 && !g.knownProfiles.isEmpty())
		newProfile = addedProfiles[0];

	g.knownProfiles = profiles;
	g.knownCollections = collections;
	if (changed)
		saveSets();

	if (!newProfile.isEmpty())
		QTimer::singleShot(0, qApp, [newProfile]() { warnNewProfile(newProfile); });
}

// ---------------------------------------------------------------- duplicating

bool duplicateProfile(const QString &source, const QString &newName, QString &error)
{
	if (liveNow()) {
		error = QStringLiteral("Stop streaming, recording, the replay buffer and the virtual camera first.");
		return false;
	}

	g.busy = true;
	const QString original = currentProfile();

	// OBS can only duplicate the Profile that is loaded right now.
	if (source != original)
		obs_frontend_set_current_profile(source.toUtf8().constData());
	if (currentProfile() != source) {
		g.busy = false;
		error = QStringLiteral("OBS did not switch to \"%1\".").arg(source);
		return false;
	}

	obs_frontend_duplicate_profile(newName.toUtf8().constData());
	const bool made = allProfiles().contains(newName);

	if (currentProfile() != original)
		obs_frontend_set_current_profile(original.toUtf8().constData());
	const bool back = currentProfile() == original;
	g.busy = false;

	if (!made) {
		error = QStringLiteral("OBS did not create the copy.");
		return false;
	}
	if (!back) {
		error = QStringLiteral("The copy was made, but OBS did not switch back to \"%1\".").arg(original);
		return false;
	}
	return true;
}

bool duplicateCollection(const QString &source, const QString &newName, QString &error)
{
	if (liveNow()) {
		error = QStringLiteral("Stop streaming, recording, the replay buffer and the virtual camera first.");
		return false;
	}

	g.busy = true;
	const QString original = currentCollection();
	const std::string folder = scenesFolder();

	// Save first, so the file on disk matches what is on screen.
	obs_frontend_save();

	// Ask OBS for a new blank Scene Collection (this also switches to it),
	// then go straight back to where the streamer was.
	if (!obs_frontend_add_scene_collection(newName.toUtf8().constData())) {
		g.busy = false;
		error = QStringLiteral("OBS refused to create a Scene Collection with that name.");
		return false;
	}
	obs_frontend_set_current_scene_collection(original.toUtf8().constData());
	const bool back = currentCollection() == original;
	g.busy = false;

	if (!back) {
		error = QStringLiteral("OBS did not switch back to \"%1\".").arg(original);
		return false;
	}

	const std::string fromFile = sceneCollectionFile(folder, source.toStdString());
	const std::string toFile = sceneCollectionFile(folder, newName.toStdString());
	if (fromFile.empty() || toFile.empty()) {
		error = QStringLiteral("Could not find the Scene Collection files in:\n%1")
				.arg(QString::fromStdString(folder));
		return false;
	}
	if (!copyCollectionFile(fromFile, toFile, newName.toStdString())) {
		error = QStringLiteral("Could not write the copy's file.");
		return false;
	}

	const size_t want = sourceCount(fromFile);
	const size_t got = sourceCount(toFile);
	if (want != got) {
		error = QStringLiteral("The copy has %1 sources, but the original has %2.")
				.arg(static_cast<qulonglong>(got))
				.arg(static_cast<qulonglong>(want));
		return false;
	}
	return true;
}

// ---------------------------------------------------------------- Set card

struct Segment {
	QString text;
	QColor color;
};

// Draws coloured pieces of text one after another. Whatever does not fit is
// cut with an ellipsis, down to nothing.
void drawSegments(QPainter &painter, const QFont &font, int x, int baseline, int available,
		  const QList<Segment> &segments)
{
	const QFontMetrics metrics(font);
	const int least = metrics.horizontalAdvance(ellipsis()) + 2;
	painter.setFont(font);

	for (const Segment &segment : segments) {
		if (available < least)
			return;
		QString text = segment.text;
		int width = metrics.horizontalAdvance(text);
		bool cut = false;
		if (width > available) {
			text = metrics.elidedText(text, Qt::ElideRight, available);
			width = metrics.horizontalAdvance(text);
			cut = true;
		}
		painter.setPen(segment.color);
		painter.drawText(x, baseline, text);
		x += width;
		available -= width;
		if (cut)
			return;
	}
}

class CardWidget : public QWidget {
public:
	enum Mode { OneLine, TwoLine, ThreeLine };

	static constexpr int kPadLeft = 11;
	static constexpr int kPadRight = 8;

	int index = 0;
	SetItem item;
	QColor accent;
	bool active = false;
	bool missingProfile = false;
	bool missingScenes = false;
	bool clickable = true;
	Mode mode = TwoLine;
	QString placement;
	bool placed = false;
	std::function<void(int)> onClick;
	QPropertyAnimation *mover = nullptr;

	explicit CardWidget(QWidget *parent) : QWidget(parent)
	{
		setAttribute(Qt::WA_Hover, true);
		mover = new QPropertyAnimation(this, "geometry", this);
		mover->setDuration(280);
		mover->setEasingCurve(easing());
	}

	static QFont nameFont() { return headingFont(15); }
	static QFont subFont() { return textFont(11); }

	static int heightFor(Mode m)
	{
		switch (m) {
		case OneLine:
			return 24;
		case TwoLine:
			return 38;
		case ThreeLine:
			return 52;
		}
		return 38;
	}

	// Width the Set name needs so it is never cut.
	int nameNeed() const
	{
		return kPadLeft + QFontMetrics(nameFont()).horizontalAdvance(item.name) + kPadRight + 2;
	}

	QList<Segment> profileSegments() const
	{
		QList<Segment> out;
		out.append(Segment{QStringLiteral("Profile "), kMuted});
		if (item.profile.isEmpty())
			out.append(Segment{QStringLiteral("None"), kFaint});
		else if (missingProfile)
			out.append(Segment{QStringLiteral("Missing"), kRed});
		else
			out.append(Segment{item.profile, kBlue});
		return out;
	}

	QList<Segment> scenesSegments() const
	{
		QList<Segment> out;
		out.append(Segment{QStringLiteral("Scenes "), kMuted});
		if (item.scenes.isEmpty())
			out.append(Segment{QStringLiteral("None"), kFaint});
		else if (missingScenes)
			out.append(Segment{QStringLiteral("Missing"), kRed});
		else
			out.append(Segment{item.scenes, kBlue});
		return out;
	}

	QList<Segment> bothSegments() const
	{
		QList<Segment> out = profileSegments();
		out.append(Segment{QStringLiteral("  |  "), QColor(0x4a, 0x55, 0x64)});
		out.append(scenesSegments());
		return out;
	}

	// Width of the full "Profile X | Scenes Y" line.
	int subLineNeed() const
	{
		const QFontMetrics metrics(subFont());
		int width = kPadLeft + kPadRight + 2;
		for (const Segment &segment : bothSegments())
			width += metrics.horizontalAdvance(segment.text);
		return width;
	}

	void setClickable(bool on)
	{
		clickable = on;
		setCursor(on ? Qt::PointingHandCursor : Qt::ArrowCursor);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing, true);

		const bool missing = missingProfile || missingScenes;
		if (missing)
			painter.setOpacity(0.62);
		else if (!clickable)
			painter.setOpacity(0.8);

		const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
		QPainterPath shape;
		shape.addRoundedRect(box, 8, 8);

		QColor fill = active ? blend(kCard, accent, 0.14) : kCard;
		if (hovered && clickable)
			fill = fill.lighter(122);
		painter.fillPath(shape, fill);

		// Curled left accent bar: clipped to the card so it follows the corners.
		painter.save();
		painter.setClipPath(shape);
		painter.fillRect(QRectF(0, 0, 4.5, height()), missing ? kRed : accent);
		painter.restore();

		painter.setPen(QPen(active ? accent : kCardBorder, 1));
		painter.setBrush(Qt::NoBrush);
		painter.drawPath(shape);

		const QFontMetrics nameMetrics(nameFont());
		const QFontMetrics subMetrics(subFont());
		const int left = kPadLeft;
		const int room = width() - kPadLeft - kPadRight;

		if (mode == OneLine) {
			const int baseline = (height() + nameMetrics.ascent() - nameMetrics.descent()) / 2;
			painter.setFont(nameFont());
			painter.setPen(kText);
			painter.drawText(left, baseline, item.name);
			const int used = nameMetrics.horizontalAdvance(item.name) + 9;
			const int subBaseline = (height() + subMetrics.ascent() - subMetrics.descent()) / 2;
			drawSegments(painter, subFont(), left + used, subBaseline, room - used, bothSegments());
			return;
		}

		int baseline = 5 + nameMetrics.ascent();
		painter.setFont(nameFont());
		painter.setPen(kText);
		painter.drawText(left, baseline, item.name);

		if (mode == TwoLine) {
			baseline = 22 + subMetrics.ascent();
			drawSegments(painter, subFont(), left, baseline, room, bothSegments());
		} else {
			baseline = 22 + subMetrics.ascent();
			drawSegments(painter, subFont(), left, baseline, room, profileSegments());
			baseline = 36 + subMetrics.ascent();
			drawSegments(painter, subFont(), left, baseline, room, scenesSegments());
		}
	}

	void enterEvent(QEnterEvent *) override
	{
		hovered = true;
		update();
	}

	void leaveEvent(QEvent *) override
	{
		hovered = false;
		update();
	}

	void mouseReleaseEvent(QMouseEvent *event) override
	{
		if (event->button() == Qt::LeftButton && clickable && rect().contains(event->position().toPoint()) &&
		    onClick)
			onClick(index);
	}

private:
	bool hovered = false;
};

// ---------------------------------------------------------------- gear button

class GearButton : public QWidget {
public:
	std::function<void()> onClick;

	explicit GearButton(QWidget *parent) : QWidget(parent)
	{
		setCursor(Qt::PointingHandCursor);
		setAttribute(Qt::WA_Hover, true);
		setToolTip(QStringLiteral("Settings"));
		setFixedSize(18, 18);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing, true);
		const QColor color = hovered ? kTeal.lighter(130) : kTeal;
		painter.translate(width() / 2.0, height() / 2.0);

		// Eight teeth around a ring, with a hole in the middle.
		painter.setPen(Qt::NoPen);
		painter.setBrush(color);
		for (int tooth = 0; tooth < 8; tooth++) {
			painter.save();
			painter.rotate(tooth * 45.0);
			painter.drawRoundedRect(QRectF(-1.6, -8.0, 3.2, 4.0), 0.8, 0.8);
			painter.restore();
		}
		painter.drawEllipse(QPointF(0, 0), 5.6, 5.6);
		painter.setBrush(kBg);
		painter.drawEllipse(QPointF(0, 0), 2.4, 2.4);
	}

	void enterEvent(QEnterEvent *) override
	{
		hovered = true;
		update();
	}

	void leaveEvent(QEvent *) override
	{
		hovered = false;
		update();
	}

	void mouseReleaseEvent(QMouseEvent *event) override
	{
		if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()) && onClick)
			onClick();
	}

private:
	bool hovered = false;
};

// ---------------------------------------------------------------- cards view

// Lays the Set cards out by hand so they can slide to new places:
//   tall dock      one column
//   narrow dock    Scenes drops to its own row on each card
//   shorter dock   more columns, side by side
//   shortest dock  one row, with Profile and Scenes beside the Set name
// Set names are never cut. Profile and Scenes text is cut as space runs out.
class CardsView : public QWidget {
public:
	static constexpr int kMargin = 5;
	static constexpr int kGap = 4;
	static constexpr int kGearRow = 20;
	static constexpr int kGearSpace = 24;

	QScrollArea *scroll = nullptr;
	GearButton *gear = nullptr;
	QList<CardWidget *> cards;
	std::function<void(int)> onSetClicked;

	explicit CardsView(QWidget *parent) : QWidget(parent) { gear = new GearButton(this); }

	int widestName() const
	{
		int widest = 0;
		for (const CardWidget *card : cards)
			widest = qMax(widest, card->nameNeed());
		return widest;
	}

	void setCardCount(int total)
	{
		while (count(cards) < total) {
			CardWidget *card = new CardWidget(this);
			card->onClick = [this](int index) {
				if (onSetClicked)
					onSetClicked(index);
			};
			card->show();
			cards.append(card);
		}
		while (count(cards) > total)
			delete cards.takeLast();
	}

	void relayout()
	{
		if (working)
			return;
		working = true;

		const int total = count(cards);
		const int fullWidth = width();
		const int viewHeight = scroll ? scroll->viewport()->height() : height();
		const int inner = fullWidth - 2 * kMargin;

		int widestSubLine = 0;
		for (const CardWidget *card : cards)
			widestSubLine = qMax(widestSubLine, card->subLineNeed());
		const int nameNeed = widestName();

		// Try a grid: fewest columns that fit the height.
		bool gridFound = false;
		int columns = 1;
		CardWidget::Mode gridMode = CardWidget::TwoLine;

		for (int tryColumns = 1; tryColumns <= total; tryColumns++) {
			const int rows = (total + tryColumns - 1) / tryColumns;
			const int cardWidth = (inner - (tryColumns - 1) * kGap) / tryColumns;
			if (cardWidth < nameNeed)
				break; // more columns would cut Set names

			const CardWidget::Mode preferred = cardWidth >= widestSubLine ? CardWidget::TwoLine
										      : CardWidget::ThreeLine;
			auto gridHeight = [&](CardWidget::Mode m) {
				return 2 * kMargin + kGearRow + rows * CardWidget::heightFor(m) + (rows - 1) * kGap;
			};

			if (gridHeight(preferred) <= viewHeight) {
				gridFound = true;
				columns = tryColumns;
				gridMode = preferred;
				break;
			}
			if (preferred == CardWidget::ThreeLine && gridHeight(CardWidget::TwoLine) <= viewHeight) {
				gridFound = true;
				columns = tryColumns;
				gridMode = CardWidget::TwoLine;
				break;
			}
		}

		int neededHeight = 2 * kMargin + kGearRow;

		if (total == 0) {
			gear->move(fullWidth - kMargin - gear->width(), kMargin + 1);
		} else if (gridFound) {
			const int cardWidth = (inner - (columns - 1) * kGap) / columns;
			const int cardHeight = CardWidget::heightFor(gridMode);
			gear->move(fullWidth - kMargin - gear->width(), kMargin + 1);

			for (int i = 0; i < total; i++) {
				const int row = i / columns;
				const int column = i % columns;
				const QRect spot(kMargin + column * (cardWidth + kGap),
						 kMargin + kGearRow + row * (cardHeight + kGap), cardWidth, cardHeight);
				place(cards[i], spot, gridMode,
				      QStringLiteral("g%1:%2:%3").arg(row).arg(column).arg(static_cast<int>(gridMode)));
			}
			const int rows = (total + columns - 1) / columns;
			neededHeight = 2 * kMargin + kGearRow + rows * cardHeight + (rows - 1) * kGap;
		} else {
			// Shortest layout: one-line cards in a row, gear at the right end.
			// If the dock is too narrow for every Set name in one row, the row
			// wraps (and scrolls) so that no Set name is ever cut.
			const int cardHeight = CardWidget::heightFor(CardWidget::OneLine);
			QList<QList<int>> rows;
			QList<int> rowNeeds;
			int rowUsed = 0;

			for (int i = 0; i < total; i++) {
				const int need = cards[i]->nameNeed();
				const int limit = rows.size() <= 1 ? inner - kGearSpace : inner;
				const bool startRow = rows.isEmpty() ||
						      (rowUsed + kGap + need > limit && !rows.last().isEmpty());
				if (startRow) {
					rows.append(QList<int>());
					rowNeeds.append(0);
					rowUsed = 0;
				}
				rowUsed += (rows.last().isEmpty() ? 0 : kGap) + need;
				rows.last().append(i);
				rowNeeds.last() = rowUsed;
			}

			for (int row = 0; row < count(rows); row++) {
				const QList<int> &members = rows[row];
				const int limit = row == 0 ? inner - kGearSpace : inner;
				const int spare = qMax(0, limit - rowNeeds[row]);
				const int share = spare / count(members);
				int x = kMargin;
				for (int column = 0; column < count(members); column++) {
					CardWidget *card = cards[members[column]];
					const int cardWidth = card->nameNeed() + share;
					const QRect spot(x, kMargin + row * (cardHeight + kGap), cardWidth, cardHeight);
					place(card, spot, CardWidget::OneLine,
					      QStringLiteral("r%1:%2").arg(row).arg(column));
					x += cardWidth + kGap;
				}
			}
			gear->move(fullWidth - kMargin - gear->width(), kMargin + (cardHeight - gear->height()) / 2);
			neededHeight = 2 * kMargin + count(rows) * cardHeight + (count(rows) - 1) * kGap;
		}

		gear->raise();
		if (minimumHeight() != neededHeight)
			setMinimumHeight(neededHeight);

		working = false;
	}

protected:
	void resizeEvent(QResizeEvent *) override { relayout(); }

	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.fillRect(rect(), kBg);
		if (cards.isEmpty()) {
			painter.setFont(textFont(11));
			painter.setPen(kMuted);
			painter.drawText(QRect(kMargin + 4, kMargin, width() - 2 * kMargin - kGearSpace, kGearRow),
					 Qt::AlignVCenter | Qt::AlignLeft,
					 QStringLiteral("No Sets yet. Open Settings to make one."));
		}
	}

private:
	bool working = false;

	// Moves a card to its spot. It slides when its place in the layout
	// changed, and simply follows the window edge otherwise.
	void place(CardWidget *card, const QRect &spot, CardWidget::Mode mode, const QString &placement)
	{
		card->mode = mode;
		const bool moved = card->placement != placement;
		card->placement = placement;

		if (moved && card->placed && motionOn()) {
			card->mover->stop();
			card->mover->setStartValue(card->geometry());
			card->mover->setEndValue(spot);
			card->mover->start();
		} else if (card->mover->state() == QAbstractAnimation::Running) {
			card->mover->setEndValue(spot);
		} else {
			card->setGeometry(spot);
		}
		card->placed = true;
		card->update();
	}
};

// ---------------------------------------------------------------- dock

const char *kSettingsStyle =
	"QWidget#pfSettings { background: #0e1014; }"
	"QLabel { color: #9aa6b4; font-size: 10px; background: transparent; }"
	"QLabel#pfHeading { color: #6f7b8a; font-size: 10px; font-weight: 700; }"
	"QFrame#pfSet { background: #181c23; border: 1px solid #2a313c; border-radius: 8px; }"
	"QLineEdit { background: #0e1014; color: #e8edf2; border: 1px solid #2a313c; border-radius: 5px;"
	"  padding: 2px 6px; min-height: 18px; font-size: 12px; }"
	"QLineEdit#pfName { font-weight: 700; font-size: 13px; }"
	"QLineEdit:focus { border-color: #14d9c4; }"
	"QComboBox { background: #0e1014; color: #2e9bff; border: 1px solid #2a313c; border-radius: 5px;"
	"  padding: 2px 6px; min-height: 18px; font-size: 11px; font-weight: 600; }"
	"QComboBox QAbstractItemView { background: #181c23; color: #e8edf2;"
	"  selection-background-color: #2a313c; selection-color: #ffffff; }"
	"QPushButton#pfPrimary { background: #14d9c4; color: #06211e; font-weight: 700; border: none;"
	"  border-radius: 5px; padding: 4px 10px; font-size: 11px; }"
	"QPushButton#pfPrimary:hover { background: #47e6d4; }"
	"QPushButton#pfPrimary:disabled { background: #2a313c; color: #6f7b8a; }"
	"QPushButton#pfDelete { color: #ff453a; background: transparent; border: 1px solid #2a313c;"
	"  border-radius: 5px; min-width: 22px; max-width: 22px; min-height: 22px; max-height: 22px; }"
	"QPushButton#pfDelete:hover { border-color: #ff453a; }"
	"QPushButton#pfDone { color: #ffa050; background: transparent; border: 2px solid #ff9646;"
	"  border-radius: 8px; padding: 1px 14px; font-weight: 800; font-size: 13px; }"
	"QPushButton#pfDone:hover { color: #1e1208; background: qlineargradient(x1:0, y1:0, x2:1, y2:0,"
	"  stop:0 #ffb86b, stop:1 #ff6a28); }"
	"QPushButton#pfDone:pressed { color: #1e1208; background: qlineargradient(x1:0, y1:0, x2:1, y2:0,"
	"  stop:0 #eba05a, stop:1 #e15a1e); }";

class DockRoot : public QWidget {
public:
	explicit DockRoot(QWidget *parent = nullptr) : QWidget(parent)
	{
		setObjectName(QStringLiteral("pfRoot"));
		setAutoFillBackground(true);
		QPalette colors = palette();
		colors.setColor(QPalette::Window, kBg);
		setPalette(colors);

		cardsScroll = new QScrollArea(this);
		cardsScroll->setFrameShape(QFrame::NoFrame);
		cardsScroll->setWidgetResizable(true);
		cardsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		cardsScroll->setStyleSheet(QStringLiteral("QScrollArea { background: #0e1014; border: none; }"));

		cards = new CardsView(cardsScroll);
		cards->scroll = cardsScroll;
		cards->onSetClicked = [](int index) {
			loadSet(index);
		};
		cards->gear->onClick = [this]() {
			openSettings();
		};
		cardsScroll->setWidget(cards);

		settingsScroll = new QScrollArea(this);
		settingsScroll->setFrameShape(QFrame::NoFrame);
		settingsScroll->setWidgetResizable(true);
		settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		settingsScroll->setStyleSheet(QStringLiteral("QScrollArea { background: #0e1014; border: none; }"));
		settingsScroll->hide();

		slider = new QPropertyAnimation(settingsScroll, "pos", this);
		slider->setEasingCurve(easing());
		connect(slider, &QPropertyAnimation::finished, this, [this]() {
			if (!settingsOpen)
				settingsScroll->hide();
		});

		refresh();
	}

	// Updates the Set cards from the current state.
	void refresh()
	{
		const QStringList profiles = allProfiles();
		const QStringList collections = allCollections();
		const QString profile = currentProfile();
		const QString scenes = currentCollection();
		const bool live = liveNow();

		cards->setCardCount(count(g.sets));
		for (int i = 0; i < count(g.sets); i++) {
			const SetItem &item = g.sets[i];
			CardWidget *card = cards->cards[i];
			card->index = i;
			card->item = item;
			card->accent = accentFor(i);
			card->missingProfile = !item.profile.isEmpty() && !profiles.contains(item.profile);
			card->missingScenes = !item.scenes.isEmpty() && !collections.contains(item.scenes);

			const bool empty = item.profile.isEmpty() && item.scenes.isEmpty();
			const bool missing = card->missingProfile || card->missingScenes;
			card->active = !empty && !missing && (item.profile.isEmpty() || item.profile == profile) &&
				       (item.scenes.isEmpty() || item.scenes == scenes);
			card->setClickable(!empty && !missing && !live);

			if (missing)
				card->setToolTip(
					QStringLiteral("Something in this Set is missing. Fix it in Settings."));
			else if (empty)
				card->setToolTip(QStringLiteral("Pick a Profile or Scenes for this Set in Settings."));
			else if (live)
				card->setToolTip(QStringLiteral("Set buttons are off while streaming or recording."));
			else
				card->setToolTip(QString());
			card->update();
		}

		setMinimumSize(2 * CardsView::kMargin + qMax(cards->widestName(), 60) + CardsView::kGearSpace,
			       2 * CardsView::kMargin + CardWidget::heightFor(CardWidget::OneLine));
		cards->relayout();
		cards->update();
	}

	void openSettings()
	{
		if (settingsOpen)
			return;
		settingsOpen = true;
		rebuildSettings();
		settingsScroll->resize(size());
		settingsScroll->show();
		settingsScroll->raise();
		slide(QPoint(width(), 0), QPoint(0, 0), 280); // arrives from the right
	}

	QSize sizeHint() const override { return QSize(300, 220); }

	void closeSettings()
	{
		if (!settingsOpen)
			return;
		settingsOpen = false;
		refresh();
		slide(settingsScroll->pos(), QPoint(width(), 0), 140); // leaves to the right
	}

protected:
	void resizeEvent(QResizeEvent *) override
	{
		cardsScroll->setGeometry(rect());
		if (slider->state() == QAbstractAnimation::Running) {
			slider->stop();
			if (!settingsOpen)
				settingsScroll->hide();
		}
		settingsScroll->setGeometry(rect());
		cards->relayout();
	}

private:
	QScrollArea *cardsScroll = nullptr;
	CardsView *cards = nullptr;
	QScrollArea *settingsScroll = nullptr;
	QPropertyAnimation *slider = nullptr;
	bool settingsOpen = false;

	void slide(const QPoint &from, const QPoint &to, int duration)
	{
		slider->stop();
		if (!motionOn()) {
			settingsScroll->move(to);
			if (!settingsOpen)
				settingsScroll->hide();
			return;
		}
		slider->setDuration(duration);
		slider->setStartValue(from);
		slider->setEndValue(to);
		slider->start();
	}

	// Rebuilding deletes the widgets, so it must never run inside one of
	// their own signals. This runs it right after.
	void rebuildSoon()
	{
		QTimer::singleShot(0, this, [this]() {
			if (settingsOpen)
				rebuildSettings();
			refresh();
		});
	}

	QLabel *heading(const QString &text, QWidget *parent)
	{
		QLabel *label = new QLabel(text, parent);
		label->setObjectName(QStringLiteral("pfHeading"));
		return label;
	}

	void fillCombo(QComboBox *combo, const QStringList &names, const QString &selected)
	{
		combo->addItem(QStringLiteral("None"), QString());
		for (const QString &name : names)
			combo->addItem(name, name);
		if (!selected.isEmpty() && !names.contains(selected))
			combo->addItem(QStringLiteral("%1 (Missing)").arg(selected), selected);
		const int at = combo->findData(selected);
		combo->setCurrentIndex(at < 0 ? 0 : at);
		combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		combo->setMinimumContentsLength(6);
	}

	void addSetCard(QVBoxLayout *column, QWidget *body, int index, const QStringList &profiles,
			const QStringList &collections)
	{
		const SetItem &item = g.sets[index];

		QFrame *frame = new QFrame(body);
		frame->setObjectName(QStringLiteral("pfSet"));
		frame->setStyleSheet(
			QStringLiteral("QFrame#pfSet { border-left: 4px solid %1; }").arg(accentFor(index).name()));
		QVBoxLayout *inside = new QVBoxLayout(frame);
		inside->setContentsMargins(8, 5, 6, 6);
		inside->setSpacing(4);

		QHBoxLayout *top = new QHBoxLayout();
		top->setSpacing(4);
		QLineEdit *name = new QLineEdit(item.name, frame);
		name->setObjectName(QStringLiteral("pfName"));
		name->setToolTip(QStringLiteral("Set name. Click to rename."));
		QPushButton *remove = new QPushButton(QString(QChar(0x2715)), frame);
		remove->setObjectName(QStringLiteral("pfDelete"));
		remove->setCursor(Qt::PointingHandCursor);
		remove->setToolTip(
			QStringLiteral("Delete this Set. The Profile and Scene Collection are not deleted."));
		top->addWidget(name, 1);
		top->addWidget(remove);
		inside->addLayout(top);

		QHBoxLayout *picks = new QHBoxLayout();
		picks->setSpacing(4);
		QComboBox *profile = new QComboBox(frame);
		QComboBox *scenes = new QComboBox(frame);
		fillCombo(profile, profiles, item.profile);
		fillCombo(scenes, collections, item.scenes);
		picks->addWidget(new QLabel(QStringLiteral("Profile"), frame));
		picks->addWidget(profile, 1);
		picks->addWidget(new QLabel(QStringLiteral("Scenes"), frame));
		picks->addWidget(scenes, 1);
		inside->addLayout(picks);

		column->addWidget(frame);

		connect(name, &QLineEdit::editingFinished, this, [this, name, index]() {
			if (index >= count(g.sets))
				return;
			const QString typed = name->text().trimmed();
			QStringList others;
			for (int i = 0; i < count(g.sets); i++)
				if (i != index)
					others << g.sets[i].name;
			if (typed.isEmpty() || nameTaken(others, typed)) {
				name->setText(g.sets[index].name); // keep the old name
				return;
			}
			if (typed != g.sets[index].name) {
				g.sets[index].name = typed;
				saveSets();
				refresh();
			}
		});

		connect(remove, &QPushButton::clicked, this, [this, index]() {
			if (index >= count(g.sets))
				return;
			g.sets.removeAt(index);
			saveSets();
			rebuildSoon();
		});

		connect(profile, &QComboBox::activated, this, [this, profile, index](int row) {
			if (index >= count(g.sets))
				return;
			const QString picked = profile->itemData(row).toString();
			const int other = picked.isEmpty() ? -1 : setUsingProfile(picked, index);
			if (other >= 0) {
				if (!confirmTake(picked, g.sets[other].name)) {
					rebuildSoon();
					return;
				}
				g.sets[other].profile.clear();
			}
			g.sets[index].profile = picked;
			saveSets();
			rebuildSoon();
		});

		connect(scenes, &QComboBox::activated, this, [this, scenes, index](int row) {
			if (index >= count(g.sets))
				return;
			const QString picked = scenes->itemData(row).toString();
			const int other = picked.isEmpty() ? -1 : setUsingScenes(picked, index);
			if (other >= 0) {
				if (!confirmTake(picked, g.sets[other].name)) {
					rebuildSoon();
					return;
				}
				g.sets[other].scenes.clear();
			}
			g.sets[index].scenes = picked;
			saveSets();
			rebuildSoon();
		});
	}

	bool confirmTake(const QString &picked, const QString &otherSet)
	{
		const QMessageBox::StandardButton answer = QMessageBox::question(
			mainWindow(), QStringLiteral("Pro-Files"),
			QStringLiteral("\"%1\" is already used by the Set \"%2\".\n\n"
				       "Picking it here will disconnect it from \"%2\".\n\nContinue?")
				.arg(picked, otherSet),
			QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
		return answer == QMessageBox::Yes;
	}

	void addDuplicateRow(QVBoxLayout *column, QWidget *body, bool forProfiles, const QStringList &names)
	{
		QHBoxLayout *row = new QHBoxLayout();
		row->setSpacing(4);

		QComboBox *source = new QComboBox(body);
		for (const QString &name : names)
			source->addItem(name, name);
		const int at = source->findData(forProfiles ? currentProfile() : currentCollection());
		if (at >= 0)
			source->setCurrentIndex(at);
		source->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		source->setMinimumContentsLength(6);

		QLineEdit *newName = new QLineEdit(body);
		newName->setPlaceholderText(QStringLiteral("New name"));

		QPushButton *go = new QPushButton(QStringLiteral("Duplicate"), body);
		go->setObjectName(QStringLiteral("pfPrimary"));
		go->setCursor(Qt::PointingHandCursor);
		go->setEnabled(false);

		row->addWidget(new QLabel(forProfiles ? QStringLiteral("Profile") : QStringLiteral("Scenes"), body));
		row->addWidget(source, 1);
		row->addWidget(newName, 1);
		row->addWidget(go);
		column->addLayout(row);

		// A new name is required: the button stays off until one is typed
		// that is not already used.
		connect(newName, &QLineEdit::textChanged, this, [go, names, source](const QString &typed) {
			const QString wanted = typed.trimmed();
			go->setEnabled(!wanted.isEmpty() && !nameTaken(names, wanted) && source->count() > 0 &&
				       !liveNow());
		});

		connect(go, &QPushButton::clicked, this, [this, source, newName, forProfiles]() {
			const QString from = source->currentData().toString();
			const QString wanted = newName->text().trimmed();
			if (from.isEmpty() || wanted.isEmpty())
				return;

			QString error;
			const bool ok = forProfiles ? duplicateProfile(from, wanted, error)
						    : duplicateCollection(from, wanted, error);
			syncLists(false);
			if (!ok)
				QMessageBox::warning(
					mainWindow(), QStringLiteral("Pro-Files"),
					QStringLiteral("Could not duplicate \"%1\".\n\n%2").arg(from, error));
			rebuildSoon();
		});
	}

	void rebuildSettings()
	{
		const QStringList profiles = allProfiles();
		const QStringList collections = allCollections();

		QWidget *body = new QWidget();
		body->setObjectName(QStringLiteral("pfSettings"));
		body->setAttribute(Qt::WA_StyledBackground, true);
		body->setStyleSheet(QString::fromLatin1(kSettingsStyle));

		QVBoxLayout *column = new QVBoxLayout(body);
		column->setContentsMargins(6, 4, 6, 6);
		column->setSpacing(4);

		// Top row: DONE sits where the gear was.
		QHBoxLayout *top = new QHBoxLayout();
		top->addWidget(heading(QStringLiteral("SETS"), body));
		top->addStretch(1);
		QPushButton *done = new QPushButton(QStringLiteral("DONE"), body);
		done->setObjectName(QStringLiteral("pfDone"));
		done->setCursor(Qt::PointingHandCursor);
		done->setFont(headingFont(13));
		top->addWidget(done);
		column->addLayout(top);
		connect(done, &QPushButton::clicked, this, [this]() { closeSettings(); });

		for (int i = 0; i < count(g.sets); i++)
			addSetCard(column, body, i, profiles, collections);

		QPushButton *add = new QPushButton(QStringLiteral("+ New Set"), body);
		add->setObjectName(QStringLiteral("pfPrimary"));
		add->setCursor(Qt::PointingHandCursor);
		column->addWidget(add);
		connect(add, &QPushButton::clicked, this, [this]() {
			SetItem item;
			item.name = nextSetName();
			g.sets.append(item);
			saveSets();
			rebuildSoon();
		});

		column->addSpacing(4);
		column->addWidget(heading(QStringLiteral("DUPLICATE"), body));
		addDuplicateRow(column, body, true, profiles);
		addDuplicateRow(column, body, false, collections);
		column->addStretch(1);

		const int scrolled = settingsScroll->verticalScrollBar()->value();
		settingsScroll->setWidget(body); // deletes the old body
		settingsScroll->verticalScrollBar()->setValue(scrolled);
	}
};

QPointer<DockRoot> gDock;

void refreshUi()
{
	if (gDock)
		gDock->refresh();
}

// ---------------------------------------------------------------- OBS events

void onFrontendEvent(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		g.knownProfiles = allProfiles();
		g.knownCollections = allCollections();
		g.loaded = true;
		refreshUi();
		break;

	case OBS_FRONTEND_EVENT_PROFILE_LIST_CHANGED:
	case OBS_FRONTEND_EVENT_PROFILE_RENAMED:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_LIST_CHANGED:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_RENAMED:
		if (!g.loaded)
			break;
		syncLists(!g.busy);
		refreshUi();
		break;

	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		if (g.loaded && !g.busy)
			QTimer::singleShot(0, qApp, []() { applyLock(true); });
		refreshUi();
		break;

	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		if (g.loaded && !g.busy)
			QTimer::singleShot(0, qApp, []() { applyLock(false); });
		refreshUi();
		break;

	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
		refreshUi();
		break;

	case OBS_FRONTEND_EVENT_EXIT:
		g.loaded = false;
		break;

	default:
		break;
	}
}

} // namespace

bool obs_module_load(void)
{
	loadSets();

	DockRoot *dock = new DockRoot();
	gDock = dock;
	if (!obs_frontend_add_dock_by_id("pro-files-dock", "Pro-Files", dock)) {
		obs_log(LOG_WARNING, "could not add the Pro-Files dock");
		delete dock;
	}

	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
	obs_log(LOG_INFO, "plugin loaded successfully (%s, build %s)", PRO_FILES_VERSION, PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
	obs_log(LOG_INFO, "plugin unloaded");
}

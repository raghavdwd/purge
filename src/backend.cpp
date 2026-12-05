#include "backend.h"

#include <QCollator>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace {

QString execExecutable(const QString &exec);

// Desktop entries are INI-like, but only the untranslated, plain keys matter
// here: the localized Name[da] lines must not win over Name.
Backend::Candidate readDesktopFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QString name, icon, comment, exec, flatpakId;
    bool hidden = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#') || line.startsWith('['))
            continue;
        const qsizetype equals = line.indexOf('=');
        if (equals < 0)
            continue;
        const QString key = line.left(equals).trimmed();
        const QString value = line.mid(equals + 1).trimmed();
        if (key == "Name" && name.isEmpty())
            name = value;
        else if (key == "Icon" && icon.isEmpty())
            icon = value;
        else if (key == "Comment" && comment.isEmpty())
            comment = value;
        else if (key == "Exec" && exec.isEmpty())
            exec = value;
        else if (key == "X-Flatpak" && flatpakId.isEmpty())
            flatpakId = value;
        else if ((key == "NoDisplay" || key == "Hidden") && value.compare("true", Qt::CaseInsensitive) == 0)
            hidden = true;
    }
    if (hidden || name.isEmpty() || exec.isEmpty())
        return {};

    // A launcher whose executable is an AppImage file belongs to that file,
    // not to a package: Gear Lever and AppImageLauncher write these.
    QString appImagePath;
    const QString executable = execExecutable(exec);
    if (executable.endsWith(".appimage", Qt::CaseInsensitive)) {
        const QString resolved = QDir::isAbsolutePath(executable)
                                       ? executable
                                       : QFileInfo(path).absolutePath() + '/' + executable;
        if (QFileInfo::exists(resolved))
            appImagePath = QFileInfo(resolved).absoluteFilePath();
    }

    Backend::Candidate candidate;
    candidate.name = name;
    candidate.iconName = icon;
    candidate.comment = comment;
    candidate.path = path;
    candidate.flatpakId = flatpakId;
    candidate.appImagePath = appImagePath;
    return candidate;
}

QString findTool(const QString &name) {
    const QString found = QStandardPaths::findExecutable(name);
    if (!found.isEmpty())
        return found;
    // pacman and flatpak live in /usr/sbin on some systems, outside PATH.
    for (const QString directory : {"/usr/bin/", "/usr/sbin/", "/bin/"})
        if (QFileInfo::exists(directory + name))
            return directory + name;
    return {};
}

// Sizes and extensions in the order a window wants them: the vector first,
// then the largest bitmaps, so a small row icon downscales from the best art.
QString resolveIconFile(const QString &name, const QStringList &directories) {
    if (name.isEmpty())
        return {};
    if (QDir::isAbsolutePath(name))
        return QFileInfo::exists(name) ? name : QString();

    static const QStringList sizes{"scalable", "512x512", "256x256", "128x128", "96x96",
                                   "64x64", "48x48", "32x32", "24x24", "16x16"};
    static const QStringList extensions{".svg", ".png", ".xpm"};
    for (const QString &base : directories) {
        for (const QString &themeDir : QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            for (const QString &size : sizes)
                for (const QString &extension : extensions) {
                    const QString path = base + '/' + themeDir + '/' + size + "/apps/" + name + extension;
                    if (QFileInfo::exists(path))
                        return path;
                }
        }
        for (const QString &extension : extensions) {
            const QString path = base + "/pixmaps/" + name + extension;
            if (QFileInfo::exists(path))
                return path;
        }
    }
    return {};
}

// The executable a launcher runs: its first token, quoted paths kept whole,
// with a leading "env" and its VAR=value words skipped.
QString execExecutable(const QString &exec) {
    QString rest = exec.trimmed();
    for (int i = 0; i < 4 && !rest.isEmpty(); ++i) {
        QString token;
        qsizetype used = 0;
        if (rest.startsWith('"')) {
            const qsizetype end = rest.indexOf('"', 1);
            token = end > 0 ? rest.mid(1, end - 1) : rest.mid(1);
            used = end > 0 ? end + 1 : rest.size();
        } else {
            token = rest.section(' ', 0, 0).section('\t', 0, 0);
            used = token.size();
        }
        if (token == "env" || (token.contains('=') && !token.contains('/'))) {
            rest = rest.mid(used).trimmed();
            continue;
        }
        return token;
    }
    return {};
}

QString formatSize(qint64 bytes) {
    const QLocale locale;
    if (bytes < 1024)
        return QString("%1 B").arg(locale.toString(bytes));
    if (bytes < 1024 * 1024)
        return QString("%1 KiB").arg(locale.toString(bytes / 1024.0, 'f', 1));
    if (bytes < static_cast<qint64>(1024) * 1024 * 1024)
        return QString("%1 MiB").arg(locale.toString(bytes / (1024.0 * 1024), 'f', 1));
    return QString("%1 GiB").arg(locale.toString(bytes / (1024.0 * 1024 * 1024), 'f', 1));
}

// "T3-Code-x86_64.AppImage" becomes "T3 Code": extension, architecture and
// version tails are packaging noise, not part of the app's name.
QString humanAppImageName(const QString &fileName) {
    QString base = fileName;
    const qsizetype dot = base.lastIndexOf('.');
    if (dot > 0 && base.mid(dot + 1).compare("appimage", Qt::CaseInsensitive) == 0)
        base = base.left(dot);
    static const QRegularExpression arch(R"re([\s_-]+(x86_64|x64|amd64|aarch64|arm64|linux64)\s*$)re",
                                          QRegularExpression::CaseInsensitiveOption);
    base.replace(arch, "");
    static const QRegularExpression version(R"re([\s_-]+v?\d+(\.\d+)+.*$)re");
    base.replace(version, "");
    base.replace('_', ' ').replace('-', ' ');
    base = base.simplified();
    return base.isEmpty() ? fileName : base;
}

QString versionFromFileName(const QString &fileName) {
    static const QRegularExpression version(R"re((\d+\.\d+(?:\.\d+)?))re");
    const auto match = version.match(fileName);
    return match.hasMatch() ? match.captured(1) : QString();
}

QString cleanSize(const QString &size) {
    // Flatpak reports sizes with a non-breaking space before the unit.
    return QString(size).replace(QChar(0xA0), ' ').trimmed();
}

} // namespace

int ApplicationModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_applications.size();
}

QVariant ApplicationModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_applications.size())
        return {};
    const Application &app = m_applications.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
        return app.name;
    case IconRole:
        return app.iconPath;
    case IconUrlRole:
        return app.iconPath.isEmpty() ? QString() : QUrl::fromLocalFile(app.iconPath).toString();
    case PackageRole:
        return app.package;
    case SourceRole:
        return app.appImage ? 2 : app.flatpak ? 1 : 0;
    case InstallationRole:
        return app.installation;
    case DescriptionRole:
        return app.description;
    case VersionRole:
        return app.version;
    case SizeRole:
        return app.size;
    case RequiredByRole:
        return app.requiredBy;
    case InstalledRole:
        return app.installed;
    default:
        return {};
    }
}

QHash<int, QByteArray> ApplicationModel::roleNames() const {
    return {{NameRole, "name"}, {IconRole, "icon"}, {IconUrlRole, "iconUrl"}, {PackageRole, "packageName"},
            {SourceRole, "source"}, {InstallationRole, "installation"}, {DescriptionRole, "description"},
            {VersionRole, "version"}, {SizeRole, "size"}, {RequiredByRole, "requiredBy"},
            {InstalledRole, "installed"}};
}

void ApplicationModel::setApplications(const QVector<Application> &applications) {
    beginResetModel();
    m_applications = applications;
    endResetModel();
}

Application ApplicationModel::applicationAt(int row) const {
    return row >= 0 && row < m_applications.size() ? m_applications.at(row) : Application{};
}

Backend::Backend(const QString &desktopDirectories, const QString &pacman, const QString &flatpak,
                 const QString &pkexec, const QString &iconDirectories, const QString &appImageDirectories,
                 QObject *parent)
    : QObject(parent),
      m_pacman(tool("pacman", pacman)),
      m_flatpak(tool("flatpak", flatpak)),
      m_pkexec(tool("pkexec", pkexec)),
      m_directories(desktopDirectories.isEmpty() ? Backend::desktopDirectories()
                                                  : desktopDirectories.split(':', Qt::SkipEmptyParts)),
      m_icons(iconDirectories.isEmpty() ? Backend::iconDirectories()
                                         : iconDirectories.split(':', Qt::SkipEmptyParts)),
      // A caller who points at fake desktop folders is testing, and gets no
      // loose AppImages from the real home unless they ask for some.
      m_appImageDirectories(!appImageDirectories.isEmpty() ? appImageDirectories.split(':', Qt::SkipEmptyParts)
                                                           : desktopDirectories.isEmpty()
                                                                 ? Backend::defaultAppImageDirectories()
                                                                 : QStringList{}) {
    m_filtered.setSourceModel(&m_model);
    m_filtered.setFilterRole(ApplicationModel::NameRole);
    m_filtered.setFilterCaseSensitivity(Qt::CaseInsensitive);

    connect(&m_remove, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
        if (!m_removing)
            return;
        const QString name = m_removingName;
        const QString output = QString::fromUtf8(m_remove.readAllStandardOutput()).trimmed();
        const QString error = QString::fromUtf8(m_remove.readAllStandardError()).trimmed();
        m_removing = false;
        m_locker.reset();
        if (code == 0 && exit == QProcess::NormalExit) {
            m_announce = tr("Removed %1").arg(name);
            setError({});
            refresh();
        } else {
            setStatus(tr("Could not remove %1").arg(name));
            setError(error.isEmpty() ? output : error);
        }
    });
    // A command that cannot start still finishes the work and lets the window close.
    connect(&m_remove, &QProcess::errorOccurred, this, [this] {
        if (!m_removing)
            return;
        const QString name = m_removingName;
        m_removing = false;
        m_locker.reset();
        setStatus(tr("Could not remove %1").arg(name));
        setError(m_remove.errorString());
    });
    refresh();
}

Backend::~Backend() {
    disconnect(&m_explicit);
    disconnect(&m_owned);
    disconnect(&m_info);
    disconnect(&m_flatpaks);
    disconnect(&m_remove);
    for (QProcess *process : {&m_explicit, &m_owned, &m_info, &m_flatpaks, &m_remove})
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
}

void Backend::setQuery(const QString &query) {
    if (m_query == query)
        return;
    m_query = query;
    m_filtered.setFilterFixedString(query);
    ++m_revision;
    emit revisionChanged();
    emit queryChanged();
}

void Backend::setStatus(const QString &status) {
    if (m_status == status)
        return;
    m_status = status;
    emit statusChanged();
}

void Backend::setError(const QString &error) {
    if (m_error == error)
        return;
    m_error = error;
    emit errorChanged();
}

void Backend::setBusy(bool busy) {
    if (m_busy == busy)
        return;
    m_busy = busy;
    emit busyChanged();
}

QString Backend::tool(const QString &name, const QString &override) {
    return override.isEmpty() ? findTool(name) : override;
}

QStringList Backend::desktopDirectories() {
    QStringList directories = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    directories << QDir::homePath() + "/.local/share/applications";
    directories.removeDuplicates();
    return directories;
}

QStringList Backend::iconDirectories() {
    QStringList directories;
    for (const QString &location : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
        directories << location + "/icons";
    directories << QDir::homePath() + "/.local/share/flatpak/exports/share/icons"
                << "/var/lib/flatpak/exports/share/icons";
    directories.removeDuplicates();
    return directories;
}

QStringList Backend::defaultAppImageDirectories() {
    return {QDir::homePath() + "/Applications", QDir::homePath() + "/AppImages",
            QDir::homePath() + "/Downloads"};
}

QString Backend::resolveIcon(const QString &name, const QStringList &directories) {
    return resolveIconFile(name, directories);
}

QVector<Backend::Candidate> Backend::readCandidates(const QStringList &directories,
                                                     const QStringList &appImageDirectories) {
    QVector<Candidate> candidates;
    QSet<QString> seen;
    for (const QString &directory : directories) {
        const QFileInfoList files = QDir(directory).entryInfoList({"*.desktop"}, QDir::Files, QDir::Name);
        for (const QFileInfo &file : files) {
            if (seen.contains(file.fileName()))
                continue;
            seen.insert(file.fileName());
            const Candidate candidate = readDesktopFile(file.absoluteFilePath());
            if (!candidate.name.isEmpty())
                candidates << candidate;
        }
    }

    // AppImages with no launcher still count as installed apps. The ones a
    // launcher already covers are skipped, so nothing is listed twice.
    QSet<QString> linked;
    for (const Candidate &candidate : candidates)
        if (!candidate.appImagePath.isEmpty()) {
            linked.insert(QFileInfo(candidate.appImagePath).absoluteFilePath());
            linked.insert(QFileInfo(candidate.appImagePath).canonicalFilePath());
        }
    for (const QString &directory : appImageDirectories) {
        for (const QFileInfo &file : QDir(directory).entryInfoList(QDir::Files, QDir::Name)) {
            if (!file.fileName().endsWith(".appimage", Qt::CaseInsensitive))
                continue;
            if (linked.contains(file.absoluteFilePath()) || linked.contains(file.canonicalFilePath()))
                continue;
            Candidate candidate;
            candidate.name = humanAppImageName(file.fileName());
            candidate.path = file.absoluteFilePath();
            candidate.appImagePath = file.absoluteFilePath();
            candidate.loose = true;
            candidates << candidate;
        }
    }
    return candidates;
}

QHash<QString, Backend::Info> Backend::parsePacmanInfo(const QString &text) {
    QHash<QString, Info> result;
    QString name;
    Info info;
    auto flush = [&] {
        if (!name.isEmpty())
            result.insert(name, info);
        name.clear();
        info = Info{};
    };
    for (const QString &line : text.split('\n')) {
        if (line.trimmed().isEmpty()) {
            flush();
            continue;
        }
        const qsizetype colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const QString key = line.left(colon).trimmed();
        const QString value = line.mid(colon + 1).trimmed();
        if (key == "Name") {
            flush();
            name = value;
        } else if (key == "Version") {
            info.version = value;
        } else if (key == "Description") {
            info.description = value;
        } else if (key == "Installed Size") {
            info.size = cleanSize(value);
        } else if (key == "Required By") {
            info.requiredBy = value == "None" ? QString() : value;
        } else if (key == "Install Date") {
            info.installed = value;
        }
    }
    flush();
    return result;
}

void Backend::refresh() {
    // A refresh during a scan replaces it; old replies are ignored by their
    // generation, but the processes have to be released first.
    for (QProcess *process : {&m_explicit, &m_owned, &m_info, &m_flatpaks}) {
        disconnect(process);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
    }

    m_candidates = readCandidates(m_directories, m_appImageDirectories);
    m_explicitDone = m_ownedDone = m_infoDone = m_flatpaksDone = false;
    m_explicitText.clear();
    m_ownedText.clear();
    m_infoText.clear();
    m_flatpakText.clear();
    setError({});
    setBusy(true);
    setStatus(tr("Scanning applications…"));

    if (m_pacman.isEmpty()) {
        setStatus(tr("Cannot find pacman"));
        setBusy(false);
        m_model.setApplications({});
        return;
    }

    ++m_generation;
    const int generation = m_generation;
    m_pending = m_flatpak.isEmpty() ? 2 : 3;

    // Each query reports once, whichever comes first, and the list is built
    // when the last one is in. None of them blocks the GUI.
    auto hook = [this, generation](QProcess *process, QString *target, bool *done) {
        connect(process, &QProcess::finished, this,
                [this, process, target, done, generation] { countFinished(process, target, done, generation); },
                Qt::SingleShotConnection);
        connect(process, &QProcess::errorOccurred, this,
                [this, process, target, done, generation] { countFinished(process, target, done, generation); },
                Qt::SingleShotConnection);
    };
    hook(&m_explicit, &m_explicitText, &m_explicitDone);
    hook(&m_owned, &m_ownedText, &m_ownedDone);
    hook(&m_info, &m_infoText, &m_infoDone);
    if (!m_flatpak.isEmpty())
        hook(&m_flatpaks, &m_flatpakText, &m_flatpaksDone);

    m_explicit.start(m_pacman, {"-Qqe"});

    QStringList paths;
    for (const Candidate &candidate : m_candidates)
        paths << candidate.path;
    m_owned.start(m_pacman, QStringList{"-Qo"} << paths);

    if (!m_flatpak.isEmpty())
        m_flatpaks.start(m_flatpak, {"list", "--app", "--columns=application,installation,version,size"});
}

void Backend::countFinished(QProcess *process, QString *target, bool *done, int generation) {
    if (*done || generation != m_generation)
        return;
    *done = true;
    *target = QString::fromUtf8(process->readAllStandardOutput());

    if (process == &m_explicit) {
        // The detail query needs the explicit list, so it takes over this
        // query's slot: one more pending, settled when it reports.
        const QStringList packages = target->split('\n', Qt::SkipEmptyParts);
        if (!packages.isEmpty()) {
            ++m_pending;
            m_info.start(m_pacman, QStringList{"-Qi"} << packages);
        }
    }
    if (--m_pending == 0)
        scanFinished();
}

void Backend::scanFinished() {
    const QStringList explicitPackages = m_explicitText.split('\n', Qt::SkipEmptyParts);
    QSet<QString> installed;
    for (const QString &line : explicitPackages)
        installed.insert(line.trimmed());

    QHash<QString, QString> ownedBy;
    static const QRegularExpression ownership(R"re(^(.+?) is owned by (\S+) \S+\s*$)re");
    for (const QString &line : m_ownedText.split('\n', Qt::SkipEmptyParts)) {
        const auto match = ownership.match(line.trimmed());
        if (match.hasMatch())
            ownedBy.insert(match.captured(1), match.captured(2));
    }

    const QHash<QString, Info> pacmanInfo = parsePacmanInfo(m_infoText);

    struct FlatpakInfo {
        QString installation;
        QString version;
        QString size;
    };
    QHash<QString, FlatpakInfo> flatpakInfo;
    for (const QString &line : m_flatpakText.split('\n', Qt::SkipEmptyParts)) {
        const QString id = line.section('\t', 0, 0).trimmed();
        if (!id.isEmpty())
            flatpakInfo.insert(id, {line.section('\t', 1, 1).trimmed(), line.section('\t', 2, 2).trimmed(),
                                    cleanSize(line.section('\t', 3, 3))});
    }

    QVector<Application> applications;
    for (const Candidate &candidate : m_candidates) {
        Application app;
        app.name = candidate.name;
        app.iconPath = resolveIcon(candidate.iconName, m_icons);
        app.desktopFile = candidate.path;
        app.description = candidate.comment;
        if (!candidate.appImagePath.isEmpty()) {
            // An AppImage carries everything it needs: its file is the app,
            // and its size and version are whatever the file itself reports.
            app.appImage = true;
            app.appImagePath = candidate.appImagePath;
            app.package = QFileInfo(candidate.appImagePath).fileName();
            app.version = versionFromFileName(app.package);
            app.size = formatSize(QFileInfo(candidate.appImagePath).size());
            applications << app;
            continue;
        }
        if (!candidate.flatpakId.isEmpty() && flatpakInfo.contains(candidate.flatpakId)) {
            const FlatpakInfo &info = flatpakInfo.value(candidate.flatpakId);
            app.flatpak = true;
            app.package = candidate.flatpakId;
            app.installation = info.installation;
            app.version = info.version;
            app.size = info.size;
            applications << app;
            continue;
        }
        const QString package = ownedBy.value(candidate.path);
        if (!package.isEmpty() && installed.contains(package)) {
            app.package = package;
            const Info info = pacmanInfo.value(package, Info{});
            app.version = info.version;
            app.size = info.size;
            app.requiredBy = info.requiredBy;
            app.installed = info.installed;
            if (!info.description.isEmpty())
                app.description = info.description;
            applications << app;
        }
    }

    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(applications.begin(), applications.end(), [&collator](const Application &a, const Application &b) {
        return collator.compare(a.name, b.name) < 0;
    });

    m_model.setApplications(applications);
    ++m_revision;
    emit revisionChanged();
    setBusy(false);
    if (!m_announce.isEmpty()) {
        setStatus(m_announce);
        m_announce.clear();
    } else {
        setStatus(tr("Ready"));
    }
}

QVariantMap Backend::details(int row) const {
    const QModelIndex filtered = m_filtered.index(row, 0);
    if (!filtered.isValid())
        return {};
    const Application app = m_model.applicationAt(m_filtered.mapToSource(filtered).row());
    return {{"name", app.name}, {"package", app.package}, {"source", app.appImage ? 2 : app.flatpak ? 1 : 0},
            {"installation", app.installation}, {"description", app.description}, {"version", app.version},
            {"size", app.size}, {"requiredBy", app.requiredBy}, {"installed", app.installed},
            {"appImage", app.appImagePath},
            {"iconUrl", app.iconPath.isEmpty() ? QString() : QUrl::fromLocalFile(app.iconPath).toString()}};
}

void Backend::remove(int row) {
    const QModelIndex filtered = m_filtered.index(row, 0);
    if (!filtered.isValid()) {
        setStatus(tr("No application selected"));
        return;
    }
    const QModelIndex source = m_filtered.mapToSource(filtered);
    const Application app = m_model.applicationAt(source.row());
    if (app.package.isEmpty())
        return;

    if (app.appImage) {
        removeAppImage(app);
        return;
    }

    QString command;
    QStringList arguments;
    if (app.flatpak && app.installation != "system") {
        command = m_flatpak;
        arguments = {"uninstall", "-y", app.package};
    } else if (app.flatpak) {
        command = m_pkexec;
        arguments = {m_flatpak, "uninstall", "-y", app.package};
    } else {
        command = m_pkexec;
        arguments = {m_pacman, "-Rns", "--noconfirm", app.package};
    }
    if (command.isEmpty()) {
        setStatus(tr("Cannot find pkexec"));
        return;
    }

    m_removingName = app.name;
    m_removing = true;
    m_locker = std::make_unique<QEventLoopLocker>();
    setError({});
    setStatus(tr("Removing %1…").arg(app.name));
    m_remove.start(command, arguments);
}

// An AppImage uninstall is deleting its file, plus the launcher that points
// at it when that launcher is the user's own. Most AppImages sit in the
// user's home and delete directly; one that does not (in /opt, say) goes
// through pkexec like a package removal.
void Backend::removeAppImage(const Application &app) {
    if (app.appImagePath.isEmpty()) {
        setStatus(tr("Could not remove %1").arg(app.name));
        return;
    }

    QStringList targets{app.appImagePath};
    if (!app.desktopFile.isEmpty()
        && (app.desktopFile.startsWith(QDir::homePath()) || QFileInfo(app.desktopFile).isWritable()))
        targets << app.desktopFile;

    QStringList failed;
    for (const QString &target : targets)
        if (!QFile::remove(target))
            failed << target;

    if (!QFileInfo::exists(app.appImagePath)) {
        m_announce = tr("Removed %1").arg(app.name);
        setError({});
        refresh();
        return;
    }
    if (m_pkexec.isEmpty()) {
        setStatus(tr("Could not remove %1").arg(app.name));
        setError(tr("Cannot find pkexec"));
        return;
    }

    m_removingName = app.name;
    m_removing = true;
    m_locker = std::make_unique<QEventLoopLocker>();
    setError({});
    setStatus(tr("Removing %1…").arg(app.name));
    m_remove.start(m_pkexec, QStringList{"rm", "-f"} << failed);
}

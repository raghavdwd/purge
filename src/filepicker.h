#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

// The abstract file picker behind which the portal implementation sits, so
// tests can inject a fake. Adapted from Omacut (MIT, David Heinemeier
// Hansson), whose picker is video-shaped; the plumbing is Omacut's.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

    virtual void openFile(const QString &title) = 0;

signals:
    void fileSelected(const QUrl &url);
    void failed(const QString &message);
};

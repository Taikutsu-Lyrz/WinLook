#pragma once

#include <QStringList>
#include <functional>

class QWidget;
class QLabel;
class QAbstractButton;

namespace FileConverter {

QString executable(const QString &custom = {});
QString nativeExecutable(const QString &custom);
QString fileeExecutable(const QString &custom = {});
QString resolveFileeSelection(const QString &path);
bool supportsLightweight(const QStringList &files);
QStringList nativeTargets(const QStringList &files);
QString lightweightExecutable();
bool removeLightweight();
qint64 downloadSize();
void download(QWidget *parent, std::function<void(QString)> finished, std::function<void(int)> progress);
using FormatPicker = std::function<void(QWidget *, const QStringList &, const QString &, std::function<void(QString)>)>;
QWidget *createPanel(QWidget *parent, const QString &executable, const QStringList &files,
                     std::function<void()> close, FormatPicker pickFormat,
                     std::function<QLabel *(const QString &)> label,
                     std::function<QAbstractButton *(const QString &, bool)> button);

}

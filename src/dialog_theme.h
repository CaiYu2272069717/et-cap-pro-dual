#pragma once

#include <QtCore/QString>

class QApplication;
class QDialog;
class QFileDialog;
class QWidget;

// Installs one application-level observer so every Qt dialog receives the
// shared interface theme and native title-bar styling when it is shown.
void installApplicationDialogTheme(QApplication &application);

// Applies the shared interface theme immediately. Existing specialized dialog
// styles are preserved, while the shared font and native title bar still apply.
void applyApplicationDialogTheme(QDialog *dialog);

// Keeps file pickers inside the application theme so their title bar and body
// match the rest of the interface instead of falling back to a native dialog.
void applyApplicationFileDialogTheme(QFileDialog *dialog);

// Opens an application-styled directory picker and returns an empty string when
// the user cancels.
QString chooseApplicationDirectory(QWidget *parent, const QString &title,
                                   const QString &directory);

// Opens an application-styled single-file picker and returns an empty string
// when the user cancels.
QString chooseApplicationOpenFile(QWidget *parent, const QString &title,
                                  const QString &directory,
                                  const QString &nameFilter);

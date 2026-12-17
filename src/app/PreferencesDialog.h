#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;

class PreferencesDialog : public QDialog {
    Q_OBJECT
public:
    explicit PreferencesDialog(QWidget* parent = nullptr);

    void accept() override;

private:
    QCheckBox* m_restoreSession;
    QCheckBox* m_newWindow;
    QCheckBox* m_checkUpdates;
    QComboBox* m_screen;
};

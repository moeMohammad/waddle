#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QSpinBox;

class PreferencesDialog : public QDialog {
    Q_OBJECT
public:
    explicit PreferencesDialog(QWidget* parent = nullptr);

    void accept() override;

private:
    QCheckBox* m_restoreSession;
    QCheckBox* m_newWindow;
    QCheckBox* m_checkUpdates;
    QSpinBox* m_wheelSpeed;
    QComboBox* m_screen;
};

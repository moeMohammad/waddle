#include "PreferencesDialog.h"

#include "Settings.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QScreen>

PreferencesDialog::PreferencesDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("Preferences"));
    auto* form = new QFormLayout(this);

    m_restoreSession = new QCheckBox(tr("Reopen the previous tabs when Waddle starts without files"), this);
    m_restoreSession->setChecked(Settings::restoreSession());
    form->addRow(m_restoreSession);

    m_newWindow = new QCheckBox(tr("Open files from the file manager in a new window instead of a tab"), this);
    m_newWindow->setChecked(Settings::openInNewWindow());
    form->addRow(m_newWindow);

    m_checkUpdates = new QCheckBox(tr("Check for updates automatically"), this);
    m_checkUpdates->setToolTip(tr("Once a day, Waddle asks GitHub for the latest version. It sends only its own version number."));
    m_checkUpdates->setChecked(Settings::checkForUpdates());
    form->addRow(m_checkUpdates);

    m_screen = new QComboBox(this);
    m_screen->addItem(tr("Same monitor as the main window"), QString());
    const QString current = Settings::presentationScreen();
    for (QScreen* s : QGuiApplication::screens()) {
        const QString label = s->model().isEmpty() ? s->name() : QStringLiteral("%1 — %2").arg(s->name(), s->model());
        m_screen->addItem(QStringLiteral("%1 (%2×%3)").arg(label).arg(s->size().width()).arg(s->size().height()), s->name());
        if (s->name() == current) m_screen->setCurrentIndex(m_screen->count() - 1);
    }
    form->addRow(tr("Presentation monitor:"), m_screen);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    form->addRow(buttons);
}

void PreferencesDialog::accept()
{
    Settings::setRestoreSession(m_restoreSession->isChecked());
    Settings::setOpenInNewWindow(m_newWindow->isChecked());
    Settings::setCheckForUpdates(m_checkUpdates->isChecked());
    Settings::setPresentationScreen(m_screen->currentData().toString());
    QDialog::accept();
}

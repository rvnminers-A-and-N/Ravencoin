// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assetupgrade.h"

#include "assetwidgets.h"
#include "guiutil.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

AssetUpgradeDialog::AssetUpgradeDialog(AssetUpgradeBackend* _backend, QWidget* parent) :
    QDialog(parent, Qt::WindowSystemMenuHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint),
    backend(_backend)
{
    setObjectName("assetUpgradeDialog");
    setWindowTitle(tr("Token-controlled addresses, mineable assets, metadata and burning"));

    labelState = AssetWidgets::text("upgradeState", this);
    QFont bold = font();
    bold.setBold(true);
    labelState->setFont(bold);

    QLabel* labelText = AssetWidgets::text("upgradeText", this);
    labelText->setTextFormat(Qt::RichText);
    const QList<QPair<QString, QString> > parts = {
        {tr("Token-controlled addresses"), tr("A token-controlled address holds coins and assets. It is opened by moving the tokens it names, for instance the owner token of an asset, or two of three owner tokens. Whoever holds the tokens controls what is in it. It is listed on its own page and isn't part of the balance of the wallet.")},
        {tr("Mineable assets"), tr("The owner of an asset can register a schedule by which units of it are created in blocks and go to the miners, and if wanted in part to the holder of the owner token. Found in Manage Assets.")},
        {tr("Metadata and permanent files"), tr("An asset can carry a file that never changes, besides the one that may. The owner can give up the right to change the metadata, for good. Found in Create Assets, Manage Assets and the asset details.")},
        {tr("Burning and reminting"), tr("Units can be burned so that the chain counts them. If the asset allows it, its owner can mint what was burned again, but never more. Found in Manage Assets and the asset details.")},
    };
    QString html = QString("<p>%1</p>").arg(GUIUtil::HtmlEscape(tr("These need new rules of the network. Their pages are hidden until the rules are active, because what they make would not be valid before.")));
    for (const QPair<QString, QString>& part : parts)
        html += QString("<p><b>%1.</b> %2</p>").arg(GUIUtil::HtmlEscape(part.first), GUIUtil::HtmlEscape(part.second));
    html += QString("<p>%1</p>").arg(GUIUtil::HtmlEscape(tr("Assets that were issued as fixed stay fixed: none of this changes what was promised about them.")));
    labelText->setText(html);

    QWidget* page = new QWidget(this);
    QVBoxLayout* pageLayout = new QVBoxLayout(page);
    pageLayout->addWidget(labelState);
    pageLayout->addWidget(labelText);
    pageLayout->addStretch(1);
    QScrollArea* area = new QScrollArea(this);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidget(page);

    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, SIGNAL(rejected()), this, SLOT(reject()));
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addWidget(area, 1);
    layout->addWidget(buttons);

    if (backend)
        connect(backend, &AssetUpgradeBackend::stateChanged, this, &AssetUpgradeDialog::update);
    update();
    resize(fontMetrics().averageCharWidth() * 90, fontMetrics().lineSpacing() * 30);
}

void AssetUpgradeDialog::update()
{
    if (backend)
        labelState->setText(stateText(backend->state()));
}

QString AssetUpgradeDialog::stateText(const AssetUpgradeState& state)
{
    QString text;
    switch (state.stage) {
    case AssetUpgradeState::Unplanned:
        text = tr("Not planned: this version has no date for these rules on this network.");
        break;
    case AssetUpgradeState::Waiting:
        text = tr("Not active on this network. Miners can signal for the rules from %1 on.").arg(GUIUtil::dateTimeStr(state.startTime));
        break;
    case AssetUpgradeState::Signalling:
        text = tr("Not active on this network. Miners are signalling: %1 of the %2 blocks so far in this window of %3; %4 are needed.").arg(state.count).arg(state.elapsed).arg(state.period).arg(state.threshold);
        break;
    case AssetUpgradeState::LockedIn:
        text = state.activeHeight > 0 ? tr("Agreed on, and active from block %1 on, in %2 blocks.").arg(state.activeHeight).arg(state.activeHeight - state.height - 1) : tr("Agreed on, and active soon.");
        break;
    case AssetUpgradeState::Active:
        text = state.activeHeight > 0 ? tr("Active on this network since block %1.").arg(state.activeHeight) : tr("Active on this network.");
        break;
    case AssetUpgradeState::Failed:
        text = tr("Not active on this network: the miners did not agree in time. Another version would have to try again.");
        break;
    default:
        text = tr("Not known yet: the chain is being loaded.");
    }
    if (state.fSyncing && !state.isActive())
        text += " " + tr("The node is still synchronizing, so this may be out of date.");
    return text;
}

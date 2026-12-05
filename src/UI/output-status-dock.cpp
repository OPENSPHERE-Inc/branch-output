/*
Branch Output Plugin
Copyright (C) 2024 OPENSPHERE Inc. info@opensphere.co.jp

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

#include <obs-module.h>
#include <util/platform.h>
#include <obs-frontend-api.h>

#include <QGridLayout>
#include <QLabel>
#include <QTimer>
#include <QString>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QHeaderView>
#include <QPushButton>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QHoverEvent>
#include <QListWidget>
#include <QPainter>
#include <QDesktopServices>
#include <QAccessible>
#include <QAccessibleWidget>
#include <QMenu>
#include <QCursor>
#include <QInputDialog>
#include <QMessageBox>
#include <QScrollBar>
#include <QApplication>
#include <QScopeGuard>
#include <QToolTip>

#include <algorithm>
#include <cmath>

#include "../branch-output.hpp"
#include "output-status-dock.hpp"

#define TIMER_INTERVAL 2000
#define SETTINGS_JSON_NAME "outputStatusDock.json"

// FIXME: Duplicated definition error with util/base.h
extern "C" {
extern void obs_log(int log_level, const char *format, ...);
}

enum OutputTableColumn {
    COLUMN_FILTER = 0,
    COLUMN_SOURCE,
    COLUMN_OUTPUT,
    COLUMN_STATUS,
    COLUMN_DROP_FRAMES,
    COLUMN_SENT_DATA_SIZE,
    COLUMN_BIT_RATE,
    COLUMN_RESET,
    COLUMN_COUNT,
};

static constexpr double NO_STAT_VALUE = -1.0;

//--- OutputStatusTable class ---//

// FIXME: Qt 6.11 crashes when QAccessibleTable drops its cached cell interfaces on a model change
// (QTBUG-149612). Remove this factory once the minimum supported OBS bundles a Qt with the fix.
static QAccessibleInterface *outputStatusTableAccessibleFactory(const QString &key, QObject *object)
{
    if (key != QLatin1String(OutputStatusTable::staticMetaObject.className())) {
        return nullptr;
    }

    auto table = qobject_cast<OutputStatusTable *>(object);
    if (!table) {
        return nullptr;
    }

    return new QAccessibleWidget(table, QAccessible::Grouping);
}

void OutputStatusTable::installAccessibilityFactory()
{
    QAccessible::installFactory(outputStatusTableAccessibleFactory);
}

void OutputStatusTable::removeAccessibilityFactory()
{
    QAccessible::removeFactory(outputStatusTableAccessibleFactory);
}

bool OutputStatusTable::isSorted(int column, Qt::SortOrder order) const
{
    const QTableWidgetItem *previous = nullptr;
    bool emptyCellSeen = false;

    for (int row = 0; row < rowCount(); row++) {
        const QTableWidgetItem *current = item(row, column);
        if (!current) {
            emptyCellSeen = true;
            continue;
        }

        // QTableModel::sort() moves rows with no item in the column to the end, in their current order.
        if (emptyCellSeen) {
            return false;
        }

        if (previous && (order == Qt::AscendingOrder ? *current < *previous : *previous < *current)) {
            return false;
        }

        previous = current;
    }

    return true;
}

// Qt's standard button texts stay in English because OBS does not load Qt's translations
static QString frontendText(const char *lookupVal)
{
    auto text = obs_frontend_get_locale_string(lookupVal);
    return QString::fromUtf8(text ? text : lookupVal);
}

// Wayland reports neither the global pointer position nor the window under it, so hover tracking relies on the
// viewport's enter/leave state there, and a resync only clears the band.
static bool isWaylandPlatform()
{
    return QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

//--- BranchOutputStatusDock class ---//

BranchOutputStatusDock::BranchOutputStatusDock(QWidget *parent)
    : QFrame(parent),
      timer(this),
      sortingColumnIndex(0),
      sortingOrder(Qt::AscendingOrder),
      ascendingIcon(":/branch-output/images/sort-ascending.svg"),
      descendingIcon(":/branch-output/images/sort-descending.svg"),
      interlockTypeAtomic(BranchOutput::INTERLOCK_TYPE_ALWAYS_ON)
{
    setMinimumWidth(320);

    // Setup statistics table
    outputTable = new OutputStatusTable(this);
    outputTable->verticalHeader()->hide();
    outputTable->horizontalHeader()->setSectionsClickable(true);
    outputTable->horizontalHeader()->setMinimumSectionSize(100);
    // On StyleChange, Qt 6.6.1/6.6.2 resize every section to the style default unless this is set
    outputTable->horizontalHeader()->setDefaultSectionSize(100);
    outputTable->horizontalHeader()->setStyleSheet("QHeaderView::section { padding: 0 8px; }");
    // A grid shrinks every cell by 1px, which would split the row band at the column borders
    outputTable->setShowGrid(false);
    outputTable->setHorizontalScrollMode(QTableView::ScrollMode::ScrollPerPixel);
    outputTable->setVerticalScrollMode(QTableView::ScrollMode::ScrollPerPixel);
    outputTable->setSelectionMode(QTableWidget::SelectionMode::NoSelection);
    outputTable->setFocusPolicy(Qt::FocusPolicy::NoFocus);
    outputTable->viewport()->setAttribute(Qt::WA_Hover, true);
    rowDelegate = new OutputTableRowDelegate(outputTable);
    outputTable->setItemDelegate(rowDelegate);
    outputTable->viewport()->installEventFilter(this);
    connect(outputTable->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() { retargetHoveredRow(); });
    outputTable->setColumnCount(COLUMN_COUNT);
    outputTable->sortItems(sortingColumnIndex, sortingOrder);

    auto createHeaderItem = [](const QString &name, const QString &text, const QIcon &icon = QIcon()) {
        auto item = new QTableWidgetItem(icon, text);
        item->setData(Qt::UserRole, name);
        return item;
    };

    outputTable->setHorizontalHeaderItem(COLUMN_FILTER, createHeaderItem("filterName", QTStr("FilterName")));
    outputTable->setHorizontalHeaderItem(COLUMN_SOURCE, createHeaderItem("sourceName", QTStr("SourceName")));
    outputTable->setHorizontalHeaderItem(COLUMN_OUTPUT, createHeaderItem("output", QTStr("Output")));
    outputTable->setHorizontalHeaderItem(COLUMN_STATUS, createHeaderItem("status", QTStr("Status")));
    outputTable->setHorizontalHeaderItem(COLUMN_DROP_FRAMES, createHeaderItem("dropFrames", QTStr("DropFrames")));
    outputTable->setHorizontalHeaderItem(COLUMN_SENT_DATA_SIZE, createHeaderItem("sentDataSize", QTStr("SentDataSize")));
    outputTable->setHorizontalHeaderItem(COLUMN_BIT_RATE, createHeaderItem("bitRate", QTStr("BitRate")));

    resetColumnIndex = COLUMN_RESET;
    outputTable->setHorizontalHeaderItem(
        resetColumnIndex, createHeaderItem("resetAll", QTStr("ResetAll"), QIcon(":/branch-output/images/reset.svg"))
    );

    connect(
        outputTable->horizontalHeader(), &QHeaderView::sectionPressed, this, &BranchOutputStatusDock::onHeaderPressed
    );
    outputTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(
        outputTable, &QTableWidget::customContextMenuRequested, this,
        &BranchOutputStatusDock::onTableContextMenuRequested
    );
    connect(&timer, &QTimer::timeout, this, &BranchOutputStatusDock::update);

    timer.setInterval(TIMER_INTERVAL);
    if (isVisible()) {
        timer.start();
    }

    // Tool buttons
    addButton = new QToolButton(this);
    addButton->setText("+"); // Shown when the theme provides no icon
    addButton->setToolTip(QTStr("AddBranchOutput"));
    setThemeID(addButton, "addIconSmall", "icon-plus");
    connect(addButton, &QToolButton::clicked, this, [this]() { showAddMenu(); });

    applyToAllLabel = new QLabel(QTStr("ApplyToAll"), this);

    enableAllButton = new QToolButton(this);
    enableAllButton->setToolTip(QTStr("EnableAll"));
    enableAllButton->setIcon(QIcon(":/branch-output/images/visible.svg"));
    enableAllButton->setEnabled(false);
    connect(enableAllButton, &QToolButton::clicked, this, [this]() { setEabnleAll(true); });

    disableAllButton = new QToolButton(this);
    disableAllButton->setToolTip(QTStr("DisableAll"));
    disableAllButton->setIcon(QIcon(":/branch-output/images/invisible.svg"));
    disableAllButton->setEnabled(false);
    connect(disableAllButton, &QToolButton::clicked, this, [this]() { setEabnleAll(false); });

    splitRecordingAllButton = new QToolButton(this);
    splitRecordingAllButton->setToolTip(QTStr("SplitAllRecordings"));
    splitRecordingAllButton->setIcon(QIcon(":/branch-output/images/scissors.svg"));
    splitRecordingAllButton->setEnabled(false);
    connect(splitRecordingAllButton, &QToolButton::clicked, this, [this]() { splitRecordingAll(); });

    pauseRecordingAllButton = new QToolButton(this);
    pauseRecordingAllButton->setToolTip(QTStr("PauseAllRecordings"));
    pauseRecordingAllButton->setIcon(QIcon(":/branch-output/images/pause.svg"));
    pauseRecordingAllButton->setEnabled(false);
    connect(pauseRecordingAllButton, &QToolButton::clicked, this, [this]() { pauseRecordingAll(); });

    unpauseRecordingAllButton = new QToolButton(this);
    unpauseRecordingAllButton->setToolTip(QTStr("UnpauseAllRecordings"));
    unpauseRecordingAllButton->setIcon(QIcon(":/branch-output/images/unpause.svg"));
    unpauseRecordingAllButton->setEnabled(false);
    connect(unpauseRecordingAllButton, &QToolButton::clicked, this, [this]() { unpauseRecordingAll(); });

    addChapterToRecordingAllButton = new QToolButton(this);
    addChapterToRecordingAllButton->setToolTip(QTStr("AddChapterToAllRecordings"));
    addChapterToRecordingAllButton->setIcon(QIcon(":/branch-output/images/chapter.svg"));
    addChapterToRecordingAllButton->setEnabled(false);
    connect(addChapterToRecordingAllButton, &QToolButton::clicked, this, [this]() { addChapterToRecordingAll(); });

    saveReplayBufferAllButton = new QToolButton(this);
    saveReplayBufferAllButton->setToolTip(QTStr("SaveAllReplayBuffers"));
    saveReplayBufferAllButton->setIcon(QIcon(":/branch-output/images/replay-save.svg"));
    saveReplayBufferAllButton->setEnabled(false);
    connect(saveReplayBufferAllButton, &QToolButton::clicked, this, [this]() { saveReplayBufferAll(); });

    interlockLabel = new QLabel(QTStr("Interlock"), this);
    interlockComboBox = new QComboBox(this);
    interlockComboBox->addItem(QTStr("AlwaysOn"), BranchOutput::INTERLOCK_TYPE_ALWAYS_ON);
    interlockComboBox->addItem(QTStr("Streaming"), BranchOutput::INTERLOCK_TYPE_STREAMING);
    interlockComboBox->addItem(QTStr("Recording"), BranchOutput::INTERLOCK_TYPE_RECORDING);
    interlockComboBox->addItem(QTStr("StreamingOrRecording"), BranchOutput::INTERLOCK_TYPE_STREAMING_RECORDING);
    interlockComboBox->addItem(QTStr("ReplayBuffer"), BranchOutput::INTERLOCK_TYPE_REPLAY_BUFFER);
    interlockComboBox->addItem(QTStr("VirtualCam"), BranchOutput::INTERLOCK_TYPE_VIRTUAL_CAM);
    interlockComboBox->addItem(QTStr("Individual"), BranchOutput::INTERLOCK_TYPE_INDIVIDUAL);
    interlockComboBox->addItem(QTStr("AlwaysOff"), BranchOutput::INTERLOCK_TYPE_ALWAYS_OFF);
    connect(interlockComboBox, &QComboBox::currentIndexChanged, this, [this](int) {
        interlockTypeAtomic.store(interlockComboBox->currentData().toInt(), std::memory_order_relaxed);
    });

    auto buttonsContainerLayout = new QHBoxLayout();
    buttonsContainerLayout->addWidget(addButton);
    buttonsContainerLayout->addSpacing(10);
    buttonsContainerLayout->addWidget(applyToAllLabel);
    buttonsContainerLayout->addSpacing(5);
    buttonsContainerLayout->addWidget(enableAllButton);
    buttonsContainerLayout->addWidget(disableAllButton);
    buttonsContainerLayout->addWidget(splitRecordingAllButton);
    buttonsContainerLayout->addWidget(pauseRecordingAllButton);
    buttonsContainerLayout->addWidget(unpauseRecordingAllButton);
    buttonsContainerLayout->addWidget(addChapterToRecordingAllButton);
    buttonsContainerLayout->addWidget(saveReplayBufferAllButton);
    buttonsContainerLayout->addStretch();
    buttonsContainerLayout->addWidget(interlockLabel);
    buttonsContainerLayout->addWidget(interlockComboBox);

    auto *outputContainerLayout = new QVBoxLayout();
    outputContainerLayout->addWidget(outputTable);
    outputContainerLayout->addLayout(buttonsContainerLayout);
    this->setLayout(outputContainerLayout);

    // Register hotkeys
    enableAllHotkey = obs_hotkey_register_frontend(
        "EnableAllBranchOutputsHotkey", obs_module_text("EnableAllHotkey"), onEanbleAllHotkeyPressed, this
    );
    disableAllHotkey = obs_hotkey_register_frontend(
        "DisableAllBranchOutputsHotkey", obs_module_text("DisableAllHotkey"), onDisableAllHotkeyPressed, this
    );
    splitRecordingAllHotkey = obs_hotkey_register_frontend(
        "SplitRecordingAllBranchOutputsHotkey", obs_module_text("SplitRecordingAllHotkey"),
        onSplitRecordingAllHotkeyPressed, this
    );
    pauseRecordingAllHotkey = obs_hotkey_register_frontend(
        "PauseRecordingAllBranchOutputsHotkey", obs_module_text("PauseRecordingAllHotkey"),
        onPauseRecordingAllHotkeyPressed, this
    );
    unpauseRecordingAllHotkey = obs_hotkey_register_frontend(
        "UnpauseRecordingAllBranchOutputsHotkey", obs_module_text("UnpauseRecordingAllHotkey"),
        onUnpauseRecordingAllHotkeyPressed, this
    );
    addChapterToRecordingAllHotkey = obs_hotkey_register_frontend(
        "AddChapterToRecordingAllBranchOutputsHotkey", obs_module_text("AddChapterToRecordingAllHotkey"),
        onAddChapterToRecordingAllHotkeyPressed, this
    );
    saveReplayBufferAllHotkey = obs_hotkey_register_frontend(
        "SaveReplayBufferAllBranchOutputsHotkey", obs_module_text("SaveReplayBufferAllHotkey"),
        onSaveReplayBufferAllHotkeyPressed, this
    );

    loadSettings();
    loadHotkeys();

    sort();

    obs_frontend_add_event_callback(onOBSFrontendEvent, this);

    obs_log(LOG_DEBUG, "BranchOutputStatusDock created");
}

BranchOutputStatusDock::~BranchOutputStatusDock()
{
    timer.stop();

    obs_frontend_remove_event_callback(onOBSFrontendEvent, this);

    // Note: saveSettings() is intentionally NOT called here.
    // On OBS 32+, the frontend API is already torn down by the time
    // the destructor runs (via obs_module_unload), so
    // obs_frontend_get_current_profile_path() returns nullptr.
    // Settings are saved in onOBSFrontendEvent(OBS_FRONTEND_EVENT_EXIT) instead.

    // Unregister hotkeys
    obs_hotkey_unregister(enableAllHotkey);
    obs_hotkey_unregister(disableAllHotkey);
    obs_hotkey_unregister(splitRecordingAllHotkey);
    obs_hotkey_unregister(pauseRecordingAllHotkey);
    obs_hotkey_unregister(unpauseRecordingAllHotkey);
    obs_hotkey_unregister(addChapterToRecordingAllHotkey);
    obs_hotkey_unregister(saveReplayBufferAllHotkey);

    obs_log(LOG_DEBUG, "BranchOutputStatusDock destroyed");
}

void BranchOutputStatusDock::loadHotkeys()
{
    obs_hotkey_update_atomic(
        [](void *context) {
            auto *dock = static_cast<BranchOutputStatusDock *>(context);
            loadHotkey(dock->enableAllHotkey, "EnableAllBranchOutputsHotkey");
            loadHotkey(dock->disableAllHotkey, "DisableAllBranchOutputsHotkey");
            loadHotkey(dock->splitRecordingAllHotkey, "SplitRecordingAllBranchOutputsHotkey");
            loadHotkey(dock->pauseRecordingAllHotkey, "PauseRecordingAllBranchOutputsHotkey");
            loadHotkey(dock->unpauseRecordingAllHotkey, "UnpauseRecordingAllBranchOutputsHotkey");
            loadHotkey(dock->addChapterToRecordingAllHotkey, "AddChapterToRecordingAllBranchOutputsHotkey");
            loadHotkey(dock->saveReplayBufferAllHotkey, "SaveReplayBufferAllBranchOutputsHotkey");
        },
        this
    );
}

void BranchOutputStatusDock::loadSettings()
{
    // Try profile-specific settings first
    OBSString profilePath = obs_frontend_get_current_profile_path();
    auto profileSettingsPath = QString("%1/%2").arg(QString(profilePath)).arg(SETTINGS_JSON_NAME);
    OBSDataAutoRelease settings = obs_data_create_from_json_file(qUtf8Printable(profileSettingsPath));

    if (!settings) {
        // Fallback to global plugin settings (backward compatibility)
        OBSString globalPath = obs_module_get_config_path(obs_current_module(), SETTINGS_JSON_NAME);
        settings = obs_data_create_from_json_file(globalPath);
    }

    if (!settings) {
        return;
    }

    applySettings(settings);

    obs_log(LOG_DEBUG, "BranchOutputStatusDock settings loaded.");
}

void BranchOutputStatusDock::applySettings(obs_data_t *settings)
{
    for (int i = 0; i < outputTable->columnCount(); i++) {
        if (i == resetColumnIndex) {
            // Skip reset button column
            continue;
        }
        auto key = outputTable->horizontalHeaderItem(i)->data(Qt::UserRole).toString();
        auto width = obs_data_get_int(settings, qUtf8Printable(QString("column.%1.width").arg(key)));
        if (width > 0) {
            outputTable->setColumnWidth(i, (int)width);
        }
    }

    interlockComboBox->setCurrentIndex(interlockComboBox->findData(obs_data_get_int(settings, "interlock")));
    interlockTypeAtomic.store(interlockComboBox->currentData().toInt(), std::memory_order_relaxed);

    auto sortingColumn = QString(obs_data_get_string(settings, "sortingColumn"));
    for (int i = 0; i < outputTable->columnCount(); i++) {
        if (outputTable->horizontalHeaderItem(i)->data(Qt::UserRole) == sortingColumn) {
            sortingColumnIndex = i;
            break;
        }
    }

    sortingOrder = (obs_data_get_int(settings, "sortingOrder") == 1) ? Qt::DescendingOrder : Qt::AscendingOrder;
}

void BranchOutputStatusDock::saveSettings()
{
    OBSDataAutoRelease settings = obs_data_create();

    for (int i = 0; i < outputTable->columnCount(); i++) {
        if (i == resetColumnIndex) {
            // Skip reset button column
            continue;
        }
        auto key = outputTable->horizontalHeaderItem(i)->data(Qt::UserRole).toString();
        obs_data_set_int(settings, qUtf8Printable(QString("column.%1.width").arg(key)), outputTable->columnWidth(i));
    }

    obs_data_set_int(settings, "interlock", interlockComboBox->currentData().toInt());
    obs_data_set_string(
        settings, "sortingColumn",
        qUtf8Printable(outputTable->horizontalHeaderItem(sortingColumnIndex)->data(Qt::UserRole).toString())
    );
    obs_data_set_int(settings, "sortingOrder", sortingOrder);

    // Save to global plugin settings (backward compatibility)
    OBSString config_dir_path = obs_module_get_config_path(obs_current_module(), "");
    os_mkdirs(config_dir_path);

    OBSString globalPath = obs_module_get_config_path(obs_current_module(), SETTINGS_JSON_NAME);
    obs_data_save_json_safe(settings, globalPath, "tmp", "bak");

    // Save to profile-specific settings
    OBSString profilePath = obs_frontend_get_current_profile_path();
    if (profilePath) {
        auto profileSettingsPath = QString("%1/%2").arg(QString(profilePath)).arg(SETTINGS_JSON_NAME);
        obs_data_save_json_safe(settings, qUtf8Printable(profileSettingsPath), "tmp", "bak");
    }

    obs_log(LOG_DEBUG, "BranchOutputStatusDock settings saved.");
}

void BranchOutputStatusDock::onOBSFrontendEvent(enum obs_frontend_event event, void *param)
{
    auto *dock = static_cast<BranchOutputStatusDock *>(param);

    switch (event) {
    case OBS_FRONTEND_EVENT_EXIT:
        dock->saveSettings();
        break;
    case OBS_FRONTEND_EVENT_PROFILE_CHANGING:
        dock->saveSettings();
        break;
    case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
        dock->loadHotkeys();

        // Defer to ensure Qt event loop has finished processing the profile change
        QMetaObject::invokeMethod(
            dock,
            [dock]() {
                dock->loadSettings();
                dock->sort();
            },
            Qt::QueuedConnection
        );
        break;
    // LIST_CHANGED follows obs_reset_source_uuids() on a duplication and precedes CHANGED,
    // which OBS delivers to the callbacks registered after the dock first.
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_LIST_CHANGED:
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
        dock->refreshOutputUuids();
        break;
    default:
        break;
    }
}

void BranchOutputStatusDock::addRow(
    BranchOutput *output, size_t streamingIndex, RowOutputType outputType, size_t groupIndex
)
{
    auto row = (int)outputTableRows.size();
    outputTableRows.push_back(new OutputTableRow(row, output, streamingIndex, outputType, groupIndex, this));

    applyEnableAllButtonEnabled();
    applyDisableAllButtonEnabled();
}

void BranchOutputStatusDock::queueAddOutput(obs_source_t *contextSource)
{
    OBSWeakSource weak = OBSGetWeakRef(contextSource);
    QMetaObject::invokeMethod(
        this, [this, weak]() { addOutput(weak); }, Qt::QueuedConnection
    );
}

void BranchOutputStatusDock::addOutput(obs_weak_source_t *contextWeak)
{
    // The strong reference keeps info.destroy from running, so the output stays alive here.
    OBSSourceAutoRelease contextSource = obs_weak_source_get_source(contextWeak);
    if (!contextSource) {
        return;
    }
    auto *output = BranchOutput::fromCallbackData(obs_obj_get_data(contextSource));
    if (!output) {
        return;
    }

    // Ensure output removed
    removeOutput(output);

    // Immediate checkbox sync when output user-enabled state changes (e.g. from hotkeys)
    connect(
        output, &BranchOutput::outputUserEnabledChanged, this, &BranchOutputStatusDock::onOutputUserEnabledChanged,
        static_cast<Qt::ConnectionType>(Qt::UniqueConnection | Qt::QueuedConnection)
    );

    // Drop the rows synchronously when the output QObject is deleted, so no row outlives its output
    // even when the queued removeOutput() from removeCallback() runs after the deferred delete.
    connect(output, &QObject::destroyed, this, &BranchOutputStatusDock::onOutputDestroyed, Qt::UniqueConnection);

    size_t groupIndex = 0;
    for (const auto &key : listRowKeys(output)) {
        addRow(output, key.streamingIndex, key.outputType, groupIndex++);
    }

    sort();
    publishOutputListSnapshot();
}

QList<OutputRowKey> BranchOutputStatusDock::listRowKeys(BranchOutput *output)
{
    OBSDataAutoRelease settings = output->getAppliedSettings();
    auto listed = output->listedOutputTypes(settings);

    QList<OutputRowKey> keys;
    if (listed.recording) {
        keys.push_back({ROW_OUTPUT_RECORDING, 0});
    }
    if (listed.replayBuffer) {
        keys.push_back({ROW_OUTPUT_REPLAY_BUFFER, 0});
    }
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (listed.streaming[i]) {
            keys.push_back({ROW_OUTPUT_STREAMING, i});
        }
    }
    if (keys.isEmpty()) {
        keys.push_back({ROW_OUTPUT_NONE, 0});
    }
    return keys;
}

void BranchOutputStatusDock::syncOutputRows(obs_weak_source_t *contextWeak)
{
    OBSSourceAutoRelease contextSource = obs_weak_source_get_source(contextWeak);
    if (!contextSource) {
        return;
    }
    auto *output = BranchOutput::fromCallbackData(obs_obj_get_data(contextSource));
    if (!output) {
        return;
    }

    QList<OutputTableRow *> rows;
    foreach (auto row, outputTableRows) {
        if (row->branchOutput == output) {
            rows.push_back(row);
        }
    }
    if (rows.isEmpty()) {
        return;
    }

    std::sort(rows.begin(), rows.end(), [](const OutputTableRow *a, const OutputTableRow *b) {
        return a->groupIndex < b->groupIndex;
    });
    QList<OutputRowKey> currentKeys;
    for (const auto row : rows) {
        currentKeys.push_back({row->outputType, row->streamingIndex});
    }

    if (currentKeys == listRowKeys(output)) {
        return;
    }

    addOutput(contextWeak);
}

void BranchOutputStatusDock::removeOutput(BranchOutput *output)
{
    // `output` is a comparison key only: it may already be deleted (queued from removeCallback(),
    // or called from ~QObject via onOutputDestroyed()). Neither this function nor its callees
    // (sort() / publishOutputListSnapshot()) may dereference any row->branchOutput.
    foreach (auto row, outputTableRows) {
        if (row->branchOutput == output) {
            // removeRow() frees the items at once but defers the cells, which queued calls still
            // reach, so the cells take over their items first.
            auto rowIndex = outputTable->row(row->filterCell->item());
            row->detachFromTable();
            outputTable->removeRow(rowIndex);
            outputTableRows.removeOne(row);
            row->deleteLater();
        }
    }

    sort();
    publishOutputListSnapshot();
}

void BranchOutputStatusDock::onOutputDestroyed(QObject *obj)
{
    removeOutput(static_cast<BranchOutput *>(obj));
}

void BranchOutputStatusDock::update()
{
    foreach (auto row, outputTableRows) {
        OBSSourceAutoRelease contextSource = obs_weak_source_get_source(row->contextWeak);
        if (!contextSource || !row->branchOutput->isInputAvailable()) {
            // Remove output whose context source is released or whose input is no longer available
            removeOutput(row->branchOutput);
            continue;
        }
        // The strong ref defers the context source's destroy (stopOutput()) past row->update()
        row->update();
    }

    applyEnableAllButtonEnabled();
    applyDisableAllButtonEnabled();
    applySplitRecordingAllButtonEnabled();
    applyPauseRecordingAllButtonEnabled();
    applyUnpauseRecordingAllButtonEnabled();
    applyAddChapterToRecordingAllButtonEnabled();
    applySaveReplayBufferAllButtonEnabled();
    sort();
}

void BranchOutputStatusDock::updateOutputToggles(BranchOutput *output)
{
    foreach (auto row, outputTableRows) {
        if (row->branchOutput == output) {
            row->updateOutputToggle();
        }
    }
}

// OBS 30.1 / 30.2 duplicate a scene collection by reassigning the UUIDs of the live sources
// (obs_reset_source_uuids()) without recreating them.
void BranchOutputStatusDock::refreshOutputUuids()
{
    int changedRows = 0;
    foreach (auto row, outputTableRows) {
        if (row->refreshUuids()) {
            changedRows++;
        }
    }

    if (changedRows == 0) {
        return;
    }

    obs_log(LOG_INFO, "Refreshed UUIDs of %d dock rows after scene collection change", changedRows);
    publishOutputListSnapshot();
}

void BranchOutputStatusDock::onOutputUserEnabledChanged()
{
    auto output = qobject_cast<BranchOutput *>(sender());
    if (output) {
        updateOutputToggles(output);
    }
}

void BranchOutputStatusDock::applyEnableAllButtonEnabled()
{
    foreach (auto row, outputTableRows) {
        if (!row->filterCell->isVisibilityChecked()) {
            enableAllButton->setEnabled(true);
            return;
        }
    }
    enableAllButton->setEnabled(false);
}

void BranchOutputStatusDock::applyDisableAllButtonEnabled()
{
    foreach (auto row, outputTableRows) {
        if (row->filterCell->isVisibilityChecked()) {
            disableAllButton->setEnabled(true);
            return;
        }
    }
    disableAllButton->setEnabled(false);
}

void BranchOutputStatusDock::applySplitRecordingAllButtonEnabled()
{
    foreach (auto row, outputTableRows) {
        if (row->status->isSplitRecordingButtonShow()) {
            splitRecordingAllButton->setEnabled(true);
            return;
        }
    }
    splitRecordingAllButton->setEnabled(false);
}

void BranchOutputStatusDock::applyPauseRecordingAllButtonEnabled()
{
    foreach (auto row, outputTableRows) {
        if (row->status->isPauseRecordingButtonShow()) {
            pauseRecordingAllButton->setEnabled(true);
            return;
        }
    }
    pauseRecordingAllButton->setEnabled(false);
}

void BranchOutputStatusDock::applyUnpauseRecordingAllButtonEnabled()
{
    foreach (auto row, outputTableRows) {
        if (row->status->isUnpauseRecordingButtonShow()) {
            unpauseRecordingAllButton->setEnabled(true);
            return;
        }
    }
    unpauseRecordingAllButton->setEnabled(false);
}

void BranchOutputStatusDock::applyAddChapterToRecordingAllButtonEnabled()
{
    foreach (auto row, outputTableRows) {
        if (row->status->isAddChapterToRecordingButtonShow()) {
            addChapterToRecordingAllButton->setEnabled(true);
            return;
        }
    }
    addChapterToRecordingAllButton->setEnabled(false);
}

void BranchOutputStatusDock::applySaveReplayBufferAllButtonEnabled()
{
    foreach (auto row, outputTableRows) {
        if (row->status->isSaveReplayBufferButtonShow()) {
            saveReplayBufferAllButton->setEnabled(true);
            return;
        }
    }
    saveReplayBufferAllButton->setEnabled(false);
}

void BranchOutputStatusDock::showEvent(QShowEvent *)
{
    timer.start(TIMER_INTERVAL);
}

void BranchOutputStatusDock::hideEvent(QHideEvent *)
{
    timer.stop();
}

bool BranchOutputStatusDock::eventFilter(QObject *obj, QEvent *event)
{
    if (obj != outputTable->viewport()) {
        return QFrame::eventFilter(obj, event);
    }

    switch (event->type()) {
    case QEvent::HoverEnter:
    case QEvent::HoverMove: {
        auto y = static_cast<QHoverEvent *>(event)->position().toPoint().y();
        rowDelegate->setHoveredRow(outputTable->rowAt(y));
        break;
    }
    case QEvent::HoverLeave:
        // macOS can report a leave when a tooltip opens under the pointer. Keep the band while the tooltip
        // shows, and check the pointer again once Qt has hidden it (300 ms after a leave).
        if (QToolTip::isVisible()) {
            resyncHoveredRow();
            QTimer::singleShot(400, this, [this]() { resyncHoveredRow(); });
        } else {
            rowDelegate->setHoveredRow(-1);
        }
        break;
    case QEvent::MouseButtonPress: {
        auto mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::LeftButton || mouseEvent->button() == Qt::RightButton) {
            rowDelegate->setSelectedRow(outputTable->rowAt(mouseEvent->position().toPoint().y()));
        }
        break;
    }
    default:
        break;
    }

    return false;
}

void BranchOutputStatusDock::setEabnleAll(bool enabled)
{
    foreach (auto row, outputTableRows) {
        if (row->groupIndex == 0) {
            // Do only once for each filters
            OBSSourceAutoRelease contextSource = obs_weak_source_get_source(row->contextWeak);
            if (contextSource) {
                obs_source_set_enabled(contextSource, enabled);
            }
        }
    }

    applyEnableAllButtonEnabled();
    applyDisableAllButtonEnabled();
}

// Per-row button visibility is refreshed only by the dock timer, which
// runs solely while the dock widget is visible; batch actions must not
// gate on it. Each filter action self-guards under outputMutex.
void BranchOutputStatusDock::splitRecordingAll()
{
    foreach (auto row, outputTableRows) {
        if (row->outputType == ROW_OUTPUT_RECORDING) {
            row->branchOutput->splitRecording();
        }
    }
}

void BranchOutputStatusDock::pauseRecordingAll()
{
    foreach (auto row, outputTableRows) {
        if (row->outputType == ROW_OUTPUT_RECORDING) {
            row->branchOutput->pauseRecording();
        }
    }
}

void BranchOutputStatusDock::unpauseRecordingAll()
{
    foreach (auto row, outputTableRows) {
        if (row->outputType == ROW_OUTPUT_RECORDING) {
            row->branchOutput->unpauseRecording();
        }
    }
}

void BranchOutputStatusDock::addChapterToRecordingAll()
{
    foreach (auto row, outputTableRows) {
        if (row->outputType == ROW_OUTPUT_RECORDING) {
            row->branchOutput->addChapterToRecording();
        }
    }
}

void BranchOutputStatusDock::saveReplayBufferAll()
{
    foreach (auto row, outputTableRows) {
        if (row->outputType == ROW_OUTPUT_REPLAY_BUFFER) {
            row->branchOutput->saveReplayBuffer();
        }
    }
}

void BranchOutputStatusDock::resetStatsAll()
{
    foreach (auto row, outputTableRows) {
        row->reset();
    }
}

static int compareText(const QString &a, const QString &b)
{
    const int result = QString::compare(a, b);
    return (result > 0) - (result < 0);
}

static int compareNumber(double a, double b)
{
    return (a > b) - (a < b);
}

int BranchOutputStatusDock::compareRows(const OutputTableRow *a, const OutputTableRow *b) const
{
    auto compareColumn = [a, b](int column) {
        auto itemA = a->cellItem(column);
        auto itemB = b->cellItem(column);
        if (!itemA || !itemB) {
            return 0;
        }
        const QVariant valueA = itemA->value();
        const QVariant valueB = itemB->value();
        if (valueA.typeId() == QMetaType::Double && valueB.typeId() == QMetaType::Double) {
            return compareNumber(valueA.toDouble(), valueB.toDouble());
        }
        return compareText(valueA.toString(), valueB.toString());
    };

    int result = compareColumn(sortingColumnIndex);
    if (result == 0 && sortingColumnIndex != COLUMN_SOURCE) {
        result = compareColumn(COLUMN_SOURCE);
    }
    if (result == 0 && sortingColumnIndex != COLUMN_FILTER) {
        result = compareColumn(COLUMN_FILTER);
    }
    if (result == 0) {
        result = compareText(a->info.outputUuid, b->info.outputUuid);
    }
    if (result != 0) {
        return (sortingOrder == Qt::DescendingOrder) ? -result : result;
    }

    if (sortingColumnIndex == COLUMN_OUTPUT) {
        return 0;
    }
    // Ascending in either sort order, so that the rows of one output keep the same order
    return a->outputOrder() - b->outputOrder();
}

void BranchOutputStatusDock::sort()
{
    if (!outputTable) {
        return;
    }

    QHeaderView *header = outputTable->horizontalHeader();
    if (!header) {
        return;
    }

    const int headerCount = header->count();
    if (headerCount <= 0) {
        return;
    }

    if (sortingColumnIndex < 0 || sortingColumnIndex >= headerCount) {
        sortingColumnIndex = 0;
    }

    auto orderedRows = outputTableRows;
    std::stable_sort(orderedRows.begin(), orderedRows.end(), [this](const OutputTableRow *a, const OutputTableRow *b) {
        return compareRows(a, b) < 0;
    });
    for (qsizetype i = 0; i < orderedRows.size(); i++) {
        orderedRows[i]->setSortRank((int)i);
    }

    // The items compare by sort rank, so an ascending sort of any column puts the rows in rank order.
    // sortItems() emits layoutChanged even when no row moves.
    if (!outputTable->isSorted(COLUMN_FILTER, Qt::AscendingOrder)) {
        outputTable->sortItems(COLUMN_FILTER, Qt::AscendingOrder);
    }
    header->setSortIndicator(sortingColumnIndex, sortingOrder);

    retargetHoveredRow();

    for (int i = 0; i < headerCount; i++) {
        if (i == sortingColumnIndex || i == resetColumnIndex) {
            continue;
        }

        QTableWidgetItem *item = outputTable->horizontalHeaderItem(i);
        if (!item) {
            continue;
        }
        item->setIcon(QIcon());
    }

    QTableWidgetItem *sortHeaderItem = outputTable->horizontalHeaderItem(sortingColumnIndex);
    if (!sortHeaderItem) {
        return;
    }
    sortHeaderItem->setIcon((sortingOrder == Qt::AscendingOrder) ? ascendingIcon : descendingIcon);
}

void BranchOutputStatusDock::onEanbleAllHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    auto dock = static_cast<BranchOutputStatusDock *>(data);
    if (pressed) {
        dock->setEabnleAll(true);
    }
}

void BranchOutputStatusDock::onDisableAllHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    auto dock = static_cast<BranchOutputStatusDock *>(data);
    if (pressed) {
        dock->setEabnleAll(false);
    }
}

void BranchOutputStatusDock::onSplitRecordingAllHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    auto dock = static_cast<BranchOutputStatusDock *>(data);
    if (pressed) {
        dock->splitRecordingAll();
    }
}

void BranchOutputStatusDock::onPauseRecordingAllHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    auto dock = static_cast<BranchOutputStatusDock *>(data);
    if (pressed) {
        dock->pauseRecordingAll();
    }
}

void BranchOutputStatusDock::onUnpauseRecordingAllHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    auto dock = static_cast<BranchOutputStatusDock *>(data);
    if (pressed) {
        dock->unpauseRecordingAll();
    }
}

void BranchOutputStatusDock::onAddChapterToRecordingAllHotkeyPressed(
    void *data, obs_hotkey_id, obs_hotkey *, bool pressed
)
{
    auto dock = static_cast<BranchOutputStatusDock *>(data);
    if (pressed) {
        dock->addChapterToRecordingAll();
    }
}

void BranchOutputStatusDock::onSaveReplayBufferAllHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    auto dock = static_cast<BranchOutputStatusDock *>(data);
    if (pressed) {
        dock->saveReplayBufferAll();
    }
}

void BranchOutputStatusDock::onHeaderPressed(int index)
{
    if (index == resetColumnIndex) {
        resetStatsAll();
    } else {
        if (sortingColumnIndex == index) {
            // Reverse order
            sortingOrder = (sortingOrder == Qt::AscendingOrder) ? Qt::DescendingOrder : Qt::AscendingOrder;
        } else {
            sortingColumnIndex = index;
            sortingOrder = Qt::AscendingOrder;
        }
        sort();
    }
}

void BranchOutputStatusDock::showAddMenu()
{
    QList<OBSSource> sources;
    {
        QList<OBSSource> enumerated;
        obs_enum_sources(
            [](void *param, obs_source_t *source) {
                static_cast<QList<OBSSource> *>(param)->append(OBSSource(source));
                return true;
            },
            &enumerated
        );

        // Checked outside obs_enum_sources(), which holds the libobs source list lock during the callback
        foreach (auto source, enumerated) {
            if (source && (obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO) && sourceInFrontend(source)) {
                sources.append(source);
            }
        }
    }
    std::sort(sources.begin(), sources.end(), [](const OBSSource &a, const OBSSource &b) {
        auto nameA = QString::fromUtf8(obs_source_get_name(a));
        auto nameB = QString::fromUtf8(obs_source_get_name(b));
        return QString::compare(nameA, nameB, Qt::CaseInsensitive) < 0;
    });

    auto menuText = [](obs_source_t *source) {
        return QString::fromUtf8(obs_source_get_name(source)).replace("&", "&&");
    };

    QMenu menu(window());
    auto programAction = menu.addAction(QTStr("Program"));
    menu.addSeparator();

    auto sourcesMenu = menu.addMenu(QTStr("AddMenu.Sources"));
    foreach (auto source, sources) {
        auto action = sourcesMenu->addAction(menuText(source));
        action->setData(QString::fromUtf8(obs_source_get_uuid(source)));
    }
    if (sourcesMenu->isEmpty()) {
        sourcesMenu->addAction(QTStr("None"))->setEnabled(false);
    }
    // The actions hold UUIDs; holding the sources through exec() would delay their destruction
    sources.clear();

    auto scenesMenu = menu.addMenu(QTStr("AddMenu.Scenes"));
    obs_frontend_source_list scenes = {};
    obs_frontend_get_scenes(&scenes);
    for (size_t i = 0; i < scenes.sources.num; i++) {
        auto action = scenesMenu->addAction(menuText(scenes.sources.array[i]));
        action->setData(QString::fromUtf8(obs_source_get_uuid(scenes.sources.array[i])));
    }
    obs_frontend_source_list_free(&scenes);
    if (scenesMenu->isEmpty()) {
        scenesMenu->addAction(QTStr("None"))->setEnabled(false);
    }

    auto selected = menu.exec(QCursor::pos());
    if (!selected) {
        return;
    }

    if (selected == programAction) {
        emit addProgramRequested();
        return;
    }

    auto uuid = selected->data().toString();
    if (uuid.isEmpty()) {
        return;
    }

    OBSSourceAutoRelease target = obs_get_source_by_uuid(qUtf8Printable(uuid));
    if (!target || obs_source_removed(target)) {
        return;
    }

    addBranchOutputFilter(target);
}

void BranchOutputStatusDock::addBranchOutputFilter(obs_source_t *target)
{
    auto displayName = obs_source_get_display_name(FILTER_ID);
    auto baseName = QString::fromUtf8(displayName ? displayName : "Branch Output");

    // Same naming as OBS's filters dialog
    auto filterName = baseName;
    for (int suffix = 2;; suffix++) {
        OBSSourceAutoRelease existing = obs_source_get_filter_by_name(target, qUtf8Printable(filterName));
        if (!existing) {
            break;
        }
        filterName = QString("%1 %2").arg(baseName, QString::number(suffix));
    }

    OBSSourceAutoRelease filter = obs_source_create(FILTER_ID, qUtf8Printable(filterName), nullptr, nullptr);
    if (!filter) {
        obs_log(LOG_ERROR, "Failed to create Branch Output filter for '%s'", obs_source_get_name(target));
        return;
    }

    obs_source_filter_add(target, filter);
    obs_log(
        LOG_INFO, "Added Branch Output filter '%s' to '%s'", qUtf8Printable(filterName), obs_source_get_name(target)
    );

    obs_frontend_open_source_filters(target);
}

void BranchOutputStatusDock::onTableContextMenuRequested(const QPoint &pos)
{
    auto tableRow = outputTable->rowAt(pos.y());
    if (tableRow < 0) {
        return;
    }

    OutputTableRow *row = nullptr;
    foreach (auto candidate, outputTableRows) {
        if (outputTable->row(candidate->filterCell->item()) == tableRow) {
            row = candidate;
            break;
        }
    }
    if (!row || obs_weak_source_expired(row->contextWeak)) {
        return;
    }

    // The dock timer can delete the row during the nested event loops below: touch no row after this
    OBSWeakSource weak = row->contextWeak.Get();
    auto isProgram = !row->info.isFilter;
    auto currentName = row->info.outputName;

    QMenu menu(window());
    auto openSettingsAction = menu.addAction(QTStr("RowMenu.OpenSettings"));
    QAction *renameAction = nullptr;
    QAction *removeAction = nullptr;
    if (isProgram) {
        menu.addSeparator();
        renameAction = menu.addAction(QTStr("RowMenu.Rename"));
        removeAction = menu.addAction(QTStr("RowMenu.Remove"));
    }

    // Qt sends the viewport no HoverLeave while the menu or a dialog opened from it is shown, so drop the hover
    // band for the whole flow and derive it again from the pointer when the flow ends.
    rowDelegate->setHoveredRow(-1);
    auto resyncHover = qScopeGuard([this]() { resyncHoveredRow(); });

    auto selected = menu.exec(outputTable->viewport()->mapToGlobal(pos));
    if (!selected) {
        return;
    }

    if (selected == openSettingsAction) {
        OBSSourceAutoRelease source = obs_weak_source_get_source(weak);
        if (!source) {
            return;
        }
        // The strong reference above keeps info.destroy from running, so the output stays alive here.
        auto output = BranchOutput::fromCallbackData(obs_obj_get_data(source));
        if (output) {
            output->openSettings();
        }
    } else if (selected == renameAction) {
        renameProgram(weak, currentName);
    } else if (selected == removeAction) {
        removeProgram(weak, currentName);
    }
}

void BranchOutputStatusDock::renameProgram(obs_weak_source_t *weak, const QString &currentName)
{
    auto input = currentName;

    while (true) {
        QInputDialog dialog(this);
        dialog.setInputMode(QInputDialog::TextInput);
        dialog.setWindowTitle(QTStr("RenameProgram.Title"));
        dialog.setLabelText(QTStr("RenameProgram.Text"));
        dialog.setTextValue(input);
        dialog.setOkButtonText(frontendText("OK"));
        dialog.setCancelButtonText(frontendText("Cancel"));
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }

        input = dialog.textValue();
        auto newName = input.trimmed();
        if (newName == currentName) {
            return;
        }
        if (newName.isEmpty()) {
            showWarning(QTStr("RenameProgram.Title"), QTStr("RenameProgram.EmptyName"));
            continue;
        }

        QString uuid;
        bool used = false;
        {
            OBSSourceAutoRelease source = obs_weak_source_get_source(weak);
            if (!source) {
                return;
            }
            used = isProgramNameUsed(newName, source);
            uuid = QString::fromUtf8(obs_source_get_uuid(source));
        }
        if (used) {
            showWarning(QTStr("RenameProgram.Title"), QTStr("RenameProgram.NameExists").arg(newName));
            continue;
        }

        emit renameProgramRequested(uuid, newName);
        return;
    }
}

void BranchOutputStatusDock::removeProgram(obs_weak_source_t *weak, const QString &currentName)
{
    QMessageBox box(
        QMessageBox::Question, QTStr("RemoveProgram.Title"), QTStr("RemoveProgram.Text").arg(currentName),
        QMessageBox::NoButton, this
    );
    box.setTextFormat(Qt::PlainText);
    auto yesButton = box.addButton(frontendText("Yes"), QMessageBox::YesRole);
    auto noButton = box.addButton(frontendText("No"), QMessageBox::NoRole);
    box.setDefaultButton(noButton);
    box.setEscapeButton(noButton);
    box.exec();
    if (box.clickedButton() != yesButton) {
        return;
    }

    QString uuid;
    {
        OBSSourceAutoRelease source = obs_weak_source_get_source(weak);
        if (!source) {
            return;
        }
        uuid = QString::fromUtf8(obs_source_get_uuid(source));
    }

    emit removeProgramRequested(uuid);
}

bool BranchOutputStatusDock::isProgramNameUsed(const QString &filterName, obs_source_t *except) const
{
    foreach (auto row, outputTableRows) {
        if (row->info.isFilter || obs_weak_source_references_source(row->contextWeak, except)) {
            continue;
        }
        if (row->info.outputName == filterName) {
            return true;
        }
    }
    return false;
}

void BranchOutputStatusDock::showWarning(const QString &title, const QString &text)
{
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, this);
    box.setTextFormat(Qt::PlainText);
    box.addButton(frontendText("OK"), QMessageBox::AcceptRole);
    box.exec();
}

int BranchOutputStatusDock::rowUnderPointer() const
{
    auto viewport = outputTable->viewport();
    if (!viewport->isVisible()) {
        return -1;
    }

    auto globalPos = QCursor::pos();
    auto pos = viewport->mapFromGlobal(globalPos);
    if (!viewport->rect().contains(pos)) {
        return -1;
    }

    if (isWaylandPlatform()) {
        if (!viewport->underMouse()) {
            return -1;
        }
    } else {
        // Cell widgets are children of the viewport. A tooltip can open under the pointer, for example
        // the Reset button's near the screen edge, and leaves the pointer on the row.
        auto widget = QApplication::widgetAt(globalPos);
        auto overTooltip = widget && widget->window()->windowType() == Qt::ToolTip;
        if (!overTooltip && widget != viewport && !viewport->isAncestorOf(widget)) {
            return -1;
        }
    }

    return outputTable->rowAt(pos.y());
}

void BranchOutputStatusDock::retargetHoveredRow()
{
    if (rowDelegate->getHoveredRow() < 0) {
        return;
    }
    rowDelegate->setHoveredRow(rowUnderPointer());
}

void BranchOutputStatusDock::resyncHoveredRow()
{
    if (isWaylandPlatform()) {
        rowDelegate->setHoveredRow(-1);
        return;
    }
    rowDelegate->setHoveredRow(rowUnderPointer());
}

//--- OutputTableRowDelegate class ---//

OutputTableRowDelegate::OutputTableRowDelegate(QTableWidget *_table)
    : QStyledItemDelegate(_table),
      table(_table),
      styleReference(new QListWidget(_table))
{
    styleReference->setVisible(false);
}

void OutputTableRowDelegate::setHoveredRow(int row)
{
    if (row == hoveredRow) {
        return;
    }

    auto previous = hoveredRow;
    hoveredRow = row;
    updateRow(previous);
    updateRow(row);
}

void OutputTableRowDelegate::setSelectedRow(int row)
{
    auto previous = selectedIndex.isValid() ? selectedIndex.row() : -1;
    if (row < 0) {
        row = -1;
    }
    if (row == previous) {
        return;
    }

    if (row < 0) {
        selectedIndex = QPersistentModelIndex();
    } else {
        selectedIndex = QPersistentModelIndex(table->model()->index(row, 0));
    }
    updateRow(previous);
    updateRow(row);
}

void OutputTableRowDelegate::updateRow(int row)
{
    if (row < 0 || row >= table->rowCount()) {
        return;
    }

    table->viewport()->update(
        QRect(0, table->rowViewportPosition(row), table->viewport()->width(), table->rowHeight(row))
    );
}

void OutputTableRowDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    auto hovered = index.row() == hoveredRow;
    auto selected = selectedIndex.isValid() && index.row() == selectedIndex.row();
    if (!hovered && !selected) {
        return;
    }

    auto model = index.model();
    QStyleOptionViewItem band(option);
    band.rect = table->visualRect(model->index(index.row(), 0))
                    .united(table->visualRect(model->index(index.row(), model->columnCount() - 1)));
    band.state.setFlag(QStyle::State_Selected, selected);
    band.state.setFlag(QStyle::State_MouseOver, hovered);
    band.state.setFlag(QStyle::State_HasFocus, false);
    band.features = QStyleOptionViewItem::None;
    band.viewItemPosition = QStyleOptionViewItem::OnlyOne;
    band.showDecorationSelected = true;
    band.text.clear();
    band.icon = QIcon();
    band.backgroundBrush = Qt::NoBrush;
    band.widget = styleReference;

    painter->save();
    painter->setClipRect(option.rect, Qt::IntersectClip);
    // Themes define the hover and selected colors only for list items, so draw the band as a list item
    styleReference->style()->drawPrimitive(QStyle::PE_PanelItemViewItem, &band, painter, styleReference);
    painter->restore();
}

//--- OutputTableRow class ---//

OutputTableRow::OutputTableRow(
    int row, BranchOutput *_branchOutput, size_t _streamingIndex, RowOutputType _outputType, size_t _groupIndex,
    BranchOutputStatusDock *parent
)
    : QObject(parent),
      branchOutput(_branchOutput),
      streamingIndex(_streamingIndex),
      outputType(_outputType),
      groupIndex(_groupIndex)
{
    parentCell = new ParentCell(QString(), QString(), parent);

    // Connected before the input name is read so that no later rename is missed
    connect(branchOutput, &BranchOutput::inputNameChanged, parentCell, &ParentCell::setTextValue, Qt::QueuedConnection);

    info.isFilter = obs_source_get_type(branchOutput->contextSource) == OBS_SOURCE_TYPE_FILTER;
    info.sourceName = branchOutput->getInputName();
    info.sourceUuid = branchOutput->getInputUuid();
    info.outputName = QString(obs_source_get_name(branchOutput->contextSource));
    info.outputUuid = QString(obs_source_get_uuid(branchOutput->contextSource));
    contextWeak = obs_source_get_weak_source(branchOutput->contextSource);

    auto rowId = QString("%1_%2_%3").arg(info.sourceName).arg(branchOutput->name).arg(groupIndex);

    filterCell = new FilterCell(rowId, branchOutput->name, branchOutput->contextSource, parent);
    parentCell->item()->setRowId(rowId);
    parentCell->setTextValue(info.sourceName);
    status = new StatusCell(rowId, QTStr("Status.Inactive"), parent);

    switch (outputType) {
    case ROW_OUTPUT_STREAMING:
        outputName = new OutputCell(
            rowId, QTStr("Streaming%1").arg(streamingIndex + 1), branchOutput->isStreamingUserEnabled(streamingIndex),
            ROW_OUTPUT_STREAMING, nullptr, parent
        );
        outputName->setToolTip(QTStr("StreamingToggleTooltip"));
        break;
    case ROW_OUTPUT_RECORDING:
        outputName = new OutputCell(
            rowId, QTStr("Recording"), branchOutput->isRecordingUserEnabled(), ROW_OUTPUT_RECORDING,
            branchOutput->contextSource, parent
        );
        outputName->setToolTip(QTStr("RecordingToggleTooltip"));
        break;
    case ROW_OUTPUT_REPLAY_BUFFER:
        outputName = new OutputCell(
            rowId, QTStr("ReplayBuffer"), branchOutput->isReplayBufferUserEnabled(), ROW_OUTPUT_REPLAY_BUFFER,
            branchOutput->contextSource, parent
        );
        outputName->setToolTip(QTStr("ReplayBufferToggleTooltip"));
        break;
    default:
        outputName = new OutputCell(rowId, QTStr("None"), true, ROW_OUTPUT_NONE, nullptr, parent);
    }

    // Connect per-output toggle to filter's user-enabled flags
    connect(outputName, &OutputCell::toggled, this, [this](bool checked) {
        switch (outputType) {
        case ROW_OUTPUT_STREAMING:
            branchOutput->setStreamingUserEnabled(streamingIndex, checked);
            break;
        case ROW_OUTPUT_RECORDING:
            branchOutput->setRecordingUserEnabled(checked);
            break;
        case ROW_OUTPUT_REPLAY_BUFFER:
            branchOutput->setReplayBufferUserEnabled(checked);
            break;
        default:
            break;
        }
    });

    droppedFrames = new LabelCell(rowId, parent);
    megabytesSent = new LabelCell(rowId, parent);
    bitrate = new LabelCell(rowId, parent);
    clearStats();

    parent->outputTable->setRowCount(row + 1);
    parent->outputTable->setItem(row, COLUMN_FILTER, filterCell->item());
    parent->outputTable->setCellWidget(row, COLUMN_FILTER, filterCell);
    parent->outputTable->setItem(row, COLUMN_SOURCE, parentCell->item());
    parent->outputTable->setCellWidget(row, COLUMN_SOURCE, parentCell);
    parent->outputTable->setItem(row, COLUMN_OUTPUT, outputName->item());
    parent->outputTable->setCellWidget(row, COLUMN_OUTPUT, outputName);
    parent->outputTable->setItem(row, COLUMN_STATUS, status->item());
    parent->outputTable->setCellWidget(row, COLUMN_STATUS, status);
    parent->outputTable->setItem(row, COLUMN_DROP_FRAMES, droppedFrames->item());
    parent->outputTable->setCellWidget(row, COLUMN_DROP_FRAMES, droppedFrames);
    parent->outputTable->setItem(row, COLUMN_SENT_DATA_SIZE, megabytesSent->item());
    parent->outputTable->setCellWidget(row, COLUMN_SENT_DATA_SIZE, megabytesSent);
    parent->outputTable->setItem(row, COLUMN_BIT_RATE, bitrate->item());
    parent->outputTable->setCellWidget(row, COLUMN_BIT_RATE, bitrate);

    parent->outputTable->setRowHeight(row, 32);

    // Setup reset button
    auto buttonsContainer = new QWidget(parent);
    auto buttonsContainerLayout = new QHBoxLayout();
    buttonsContainerLayout->setContentsMargins(0, 0, 0, 0);
    buttonsContainer->setLayout(buttonsContainerLayout);

    auto resetButton = new QToolButton(parent);
    resetButton->setIcon(QIcon(":/branch-output/images/reset.svg"));
    resetButton->setToolTip(QTStr("Reset"));
    connect(resetButton, &QToolButton::clicked, this, [this]() { reset(); });

    buttonsContainerLayout->addWidget(resetButton, 0, Qt::AlignCenter);
    parent->outputTable->setCellWidget(row, COLUMN_RESET, buttonsContainer);

    // Setup status buttons
    connect(status, &StatusCell::splitRecordingButtonClicked, this, [this]() { splitRecording(); });
    connect(status, &StatusCell::pauseRecordingButtonClicked, this, [this]() { pauseRecording(); });
    connect(status, &StatusCell::unpauseRecordingButtonClicked, this, [this]() { unpauseRecording(); });
    connect(status, &StatusCell::addChapterToRecordingButtonClicked, this, [this]() { addChapterToRecording(); });
    connect(status, &StatusCell::saveReplayBufferButtonClicked, this, [this]() { branchOutput->saveReplayBuffer(); });

    connect(parentCell, &ParentCell::clicked, this, [this]() { openSettings(); });

    // Setup rename event
    connect(filterCell, &FilterCell::renamed, this, [this, parent](const QString &newName) {
        info.outputName = newName;
        updateRowId(); // Update row ID with new filter name
        parent->sort();
        parent->publishOutputListSnapshot();
    });
    connect(parentCell, &ParentCell::renamed, this, [this, parent](const QString &newName) {
        info.sourceName = newName;
        updateRowId(); // Update row ID with new source name
        parent->sort();
        parent->publishOutputListSnapshot();
    });
}

OutputTableRow::~OutputTableRow()
{
    disconnect(this);
}

void OutputTableRow::updateOutputToggle()
{
    // Sync per-output toggle checkbox with filter's user-enabled flags.
    // Only update when the state has actually changed to avoid unnecessary work
    // and prevent potential UI glitch if the user is clicking the checkbox.
    bool desiredChecked = false;
    switch (outputType) {
    case ROW_OUTPUT_STREAMING:
        desiredChecked = branchOutput->isStreamingUserEnabled(streamingIndex);
        break;
    case ROW_OUTPUT_RECORDING:
        desiredChecked = branchOutput->isRecordingUserEnabled();
        break;
    case ROW_OUTPUT_REPLAY_BUFFER:
        desiredChecked = branchOutput->isReplayBufferUserEnabled();
        break;
    default:
        break;
    }
    if (outputName->isChecked() != desiredChecked) {
        outputName->setChecked(desiredChecked);
    }
}

uint64_t OutputTableRow::currentStartCount() const
{
    switch (outputType) {
    case ROW_OUTPUT_STREAMING:
        if (streamingIndex < MAX_SERVICES) {
            return branchOutput->streamings[streamingIndex].startCount.load();
        }
        return 0;
    case ROW_OUTPUT_RECORDING:
        return branchOutput->recordingStartCount.load();
    case ROW_OUTPUT_REPLAY_BUFFER:
        return branchOutput->replayBufferStartCount.load();
    default:
        return 0;
    }
}

uint64_t OutputTableRow::currentBytesStartCount() const
{
    if (outputType == ROW_OUTPUT_RECORDING) {
        return branchOutput->recordingBytesStartCount.load();
    }
    return currentStartCount();
}

// Imitate UI/window-basic-stats.cpp
void OutputTableRow::update()
{
    updateOutputToggle();

    obs_output_t *output;

    switch (outputType) {
    case ROW_OUTPUT_STREAMING:
        output = branchOutput->streamings[streamingIndex].output.Get();
        break;
    case ROW_OUTPUT_RECORDING:
        output = branchOutput->recordingOutput.Get();
        break;
    case ROW_OUTPUT_REPLAY_BUFFER:
        output = branchOutput->replayBufferOutput.Get();
        break;
    default:
        output = nullptr;
        break;
    }

    // Status display
    if (output) {
        bool reconnecting;
        bool stopping;
        // Only recording can be paused
        bool paused = branchOutput->recordingOutput.Get() && obs_output_paused(branchOutput->recordingOutput.Get());

        switch (outputType) {
        case ROW_OUTPUT_STREAMING:
            stopping = branchOutput->streamings[streamingIndex].stopping;
            reconnecting = output && !stopping ? !obs_output_active(output) || obs_output_reconnecting(output) : false;
            break;
        default:
            stopping = false;
            reconnecting = false;
            break;
        }

        if (reconnecting) {
            status->setTextValue(QTStr("Status.Reconnecting"));
            status->setTheme("error", "text-danger");
            status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_NONE);
            status->setSplitRecordingButtonShow(false);
            status->setPauseRecordingButtonShow(false);
            status->setUnpauseRecordingButtonShow(false);
            status->setAddChapterToRecordingButtonShow(false);
            status->setAddChapterToRecordingButtonShow(false);
            status->setSaveReplayBufferButtonShow(false);
        } else {
            // Blanking suffix for status text
            QString blankSuffix;
            auto blankingState = branchOutput->getBlankingState();
            if (blankingState == BranchOutput::BLANKING_STATE_VIDEO_AND_AUDIO) {
                blankSuffix = QTStr("Status.BlankMutedSuffix");
            } else if (blankingState == BranchOutput::BLANKING_STATE_VIDEO) {
                blankSuffix = QTStr("Status.BlankSuffix");
            }

            switch (outputType) {
            case ROW_OUTPUT_STREAMING:
                if (stopping) {
                    status->setTextValue(QTStr("Status.Stopping"));
                    status->setTheme("", "");
                    status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_NONE);
                } else {
                    status->setTextValue(QTStr("Status.Streaming") + blankSuffix);
                    status->setTheme("good", "text-success");
                    status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_STREAMING);
                }

                status->setSplitRecordingButtonShow(false);
                status->setPauseRecordingButtonShow(false);
                status->setUnpauseRecordingButtonShow(false);
                status->setAddChapterToRecordingButtonShow(false);
                status->setSaveReplayBufferButtonShow(false);
                break;
            case ROW_OUTPUT_RECORDING:
                if (paused) {
                    status->setTextValue(QTStr("Status.Paused") + blankSuffix);
                    status->setTheme("", "");
                    status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_RECORDING_PAUSED);
                } else {
                    status->setTextValue(QTStr("Status.Recording") + blankSuffix);
                    status->setTheme("good", "text-success");
                    status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_RECORDING);
                }
                status->setSplitRecordingButtonShow(branchOutput->canSplitRecording());
                status->setPauseRecordingButtonShow(!paused && branchOutput->canPauseRecording());
                status->setUnpauseRecordingButtonShow(paused && branchOutput->canPauseRecording());
                status->setAddChapterToRecordingButtonShow(branchOutput->canAddChapterToRecording());
                status->setSaveReplayBufferButtonShow(false);
                break;
            case ROW_OUTPUT_REPLAY_BUFFER:
                status->setTextValue(QTStr("Status.ReplayBuffer") + blankSuffix);
                status->setTheme("good", "text-success");
                status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_REPLAY_BUFFER);
                status->setSplitRecordingButtonShow(false);
                status->setPauseRecordingButtonShow(false);
                status->setUnpauseRecordingButtonShow(false);
                status->setAddChapterToRecordingButtonShow(false);
                status->setSaveReplayBufferButtonShow(branchOutput->replayBufferActive);
                break;
            default:
                status->setTextValue(QTStr("Status.Inactive"));
                status->setTheme("good", "text-success");
                status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_NONE);
                status->setSplitRecordingButtonShow(false);
                status->setPauseRecordingButtonShow(false);
                status->setUnpauseRecordingButtonShow(false);
                status->setAddChapterToRecordingButtonShow(false);
                status->setSaveReplayBufferButtonShow(false);
            }
        }
    } else {
        if (outputType == ROW_OUTPUT_REPLAY_BUFFER && branchOutput->replayBufferActive) {
            status->setTextValue(QTStr("Status.ReplayBuffer"));
            status->setTheme("good", "text-success");
            status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_REPLAY_BUFFER);
            status->setSaveReplayBufferButtonShow(true);
            status->setSplitRecordingButtonShow(false);
            status->setPauseRecordingButtonShow(false);
            status->setUnpauseRecordingButtonShow(false);
            status->setAddChapterToRecordingButtonShow(false);
            return;
        }
        if (outputType == ROW_OUTPUT_RECORDING && branchOutput->recordingPending) {
            status->setTextValue(QTStr("Status.Pending"));
        } else {
            status->setTextValue(QTStr("Status.Inactive"));
        }
        status->setTheme("", "");
        status->setIconShow(StatusCell::StatusIcon::STATUS_ICON_NONE);
        status->setSplitRecordingButtonShow(false);
        status->setPauseRecordingButtonShow(false);
        status->setUnpauseRecordingButtonShow(false);
        status->setAddChapterToRecordingButtonShow(false);
        status->setSaveReplayBufferButtonShow(false);
        clearStats();
        return;
    }

    uint64_t startCount = currentStartCount();
    if (startCount != baselineStartCount) {
        first_total = 0;
        first_dropped = 0;
        baselineStartCount = startCount;
    }
    uint64_t bytesStartCount = currentBytesStartCount();
    if (bytesStartCount != baselineBytesStartCount) {
        first_bytes = 0;
        baselineBytesStartCount = bytesStartCount;
    }

    uint64_t totalBytes = obs_output_get_total_bytes(output);
    uint64_t curTime = os_gettime_ns();
    uint64_t bytesSent = totalBytes;

    if (bytesSent < lastBytesSent) {
        bytesSent = 0;
    }
    if (bytesSent == 0) {
        lastBytesSent = 0;
    }

    uint64_t bitsBetween = (bytesSent - lastBytesSent) * 8;
    long double timePassed = (long double)(curTime - lastBytesSentTime) / 1000000000.0l;
    kbps = (long double)bitsBetween / timePassed / 1000.0l;

    if (timePassed < 0.01l) {
        kbps = 0.0l;
    }

    // Counters can also restart without a new start count (e.g. a failed reconnect attempt)
    if (totalBytes < first_bytes) {
        first_bytes = 0;
    }

    // The sort values are rounded to the displayed precision so that rows showing the same text tie
    const uint64_t sentBytes = totalBytes - first_bytes;
    long double unitBytes = 1024.0l * 1024.0l;
    long double num = (long double)sentBytes / unitBytes;
    const char *unit = "MiB";
    if (num > 1024) {
        num /= 1024;
        unitBytes *= 1024.0l;
        unit = "GiB";
    }
    if (outputType != ROW_OUTPUT_NONE && outputType != ROW_OUTPUT_REPLAY_BUFFER) {
        const long double shownSize = std::round(num * 10.0l) / 10.0l;
        const QString sentSizeStr = QString("%1 %2").arg((double)shownSize, 0, 'f', 1).arg(unit);
        megabytesSent->setTextValue(sentSizeStr, (double)(shownSize * unitBytes));
    } else {
        megabytesSent->setTextValue("", NO_STAT_VALUE);
    }

    num = kbps;
    long double unitKbps = 1.0l;
    unit = "kb/s";
    if (num >= 10'000) {
        num /= 1000;
        unitKbps = 1000.0l;
        unit = "Mb/s";
    }
    if (outputType != ROW_OUTPUT_NONE && outputType != ROW_OUTPUT_REPLAY_BUFFER) {
        const long double shownRate = std::round(num);
        const QString bitrateStr = QString("%1 %2").arg((double)shownRate, 0, 'f', 0).arg(unit);
        bitrate->setTextValue(bitrateStr, (double)(shownRate * unitKbps));
    } else {
        bitrate->setTextValue("", NO_STAT_VALUE);
    }

    // Calculate statistics
    int total = output ? obs_output_get_total_frames(output) : 0;
    int dropped = output ? obs_output_get_frames_dropped(output) : 0;

    if (total < first_total || dropped < first_dropped) {
        first_total = 0;
        first_dropped = 0;
    }

    total -= first_total;
    dropped -= first_dropped;

    num = total ? (long double)dropped / (long double)total * 100.0l : 0.0l;
    const long double shownDropRate = std::round(num * 10.0l) / 10.0l;

    QString dropFramesStr =
        QString("%1 / %2 (%3%)")
            .arg(QString::number(dropped), QString::number(total), QString::number((double)shownDropRate, 'f', 1));
    if (outputType != ROW_OUTPUT_NONE) {
        droppedFrames->setTextValue(dropFramesStr, (double)shownDropRate);
    } else {
        droppedFrames->setTextValue("", NO_STAT_VALUE);
    }

    if (num > 5.0l) {
        setThemeID(droppedFrames, "error", "text-danger");
    } else if (num > 1.0l) {
        setThemeID(droppedFrames, "warning", "text-warning");
    } else {
        setThemeID(droppedFrames, "", "");
    }

    lastBytesSent = bytesSent;
    lastBytesSentTime = curTime;
}

void OutputTableRow::reset()
{
    // The strong ref defers the context source's destroy (stopOutput()) past the output access below
    OBSSourceAutoRelease contextSource = obs_weak_source_get_source(contextWeak);
    if (!contextSource) {
        clearStats();
        return;
    }

    OBSOutputAutoRelease output;
    uint64_t startCount = 0;
    uint64_t bytesStartCount = 0;

    pthread_mutex_lock(&branchOutput->outputMutex);
    {
        OBSMutexAutoUnlock locked(&branchOutput->outputMutex);

        switch (outputType) {
        case ROW_OUTPUT_STREAMING:
            if (streamingIndex < MAX_SERVICES) {
                output = obs_output_get_ref(branchOutput->streamings[streamingIndex].output);
            }
            break;
        case ROW_OUTPUT_RECORDING:
            output = obs_output_get_ref(branchOutput->recordingOutput);
            break;
        case ROW_OUTPUT_REPLAY_BUFFER:
            output = obs_output_get_ref(branchOutput->replayBufferOutput);
            break;
        default:
            break;
        }

        // Read before the counters: a run starting in between then leaves a stale count here for
        // update() to detect, never the new count paired with the previous run's counters.
        startCount = currentStartCount();
        bytesStartCount = currentBytesStartCount();
    }

    if (!output) {
        clearStats();
        return;
    }

    baselineStartCount = startCount;
    baselineBytesStartCount = bytesStartCount;
    first_total = obs_output_get_total_frames(output);
    first_dropped = obs_output_get_frames_dropped(output);
    first_bytes = obs_output_get_total_bytes(output);
    droppedFrames->setTextValue(QString("0 / 0 (0)"), 0.0);
    if (outputType != ROW_OUTPUT_REPLAY_BUFFER) {
        megabytesSent->setTextValue(QString("0 MiB"), 0.0);
        bitrate->setTextValue(QString("0 kb/s"), 0.0);
    } else {
        megabytesSent->setTextValue("", NO_STAT_VALUE);
        bitrate->setTextValue("", NO_STAT_VALUE);
    }
}

void OutputTableRow::clearStats()
{
    droppedFrames->setTextValue("", NO_STAT_VALUE);
    megabytesSent->setTextValue("", NO_STAT_VALUE);
    bitrate->setTextValue("", NO_STAT_VALUE);
}

void OutputTableRow::splitRecording()
{
    if (outputType != ROW_OUTPUT_RECORDING) {
        return;
    }

    branchOutput->splitRecording();
}

void OutputTableRow::pauseRecording()
{
    if (outputType != ROW_OUTPUT_RECORDING) {
        return;
    }

    branchOutput->pauseRecording();
}

void OutputTableRow::unpauseRecording()
{
    if (outputType != ROW_OUTPUT_RECORDING) {
        return;
    }

    branchOutput->unpauseRecording();
}

void OutputTableRow::addChapterToRecording()
{
    if (outputType != ROW_OUTPUT_RECORDING) {
        return;
    }

    branchOutput->addChapterToRecording();
}

void OutputTableRow::openSettings()
{
    // The strong ref defers the context source's destroy past the hook call below
    OBSSourceAutoRelease contextSource = obs_weak_source_get_source(contextWeak);
    if (!contextSource) {
        return;
    }

    branchOutput->openSettings();
}

bool OutputTableRow::refreshUuids()
{
    // The strong ref defers the context source's destroy past the reads below
    OBSSourceAutoRelease contextSource = obs_weak_source_get_source(contextWeak);
    if (!contextSource) {
        return false;
    }

    auto sourceUuid = branchOutput->getInputUuid();
    auto outputUuid = QString(obs_source_get_uuid(contextSource));
    if (sourceUuid == info.sourceUuid && outputUuid == info.outputUuid) {
        return false;
    }

    info.sourceUuid = sourceUuid;
    info.outputUuid = outputUuid;
    return true;
}

void OutputTableRow::detachFromTable()
{
    filterCell->takeItemFromTable();
    parentCell->takeItemFromTable();
    outputName->takeItemFromTable();
    status->takeItemFromTable();
    droppedFrames->takeItemFromTable();
    megabytesSent->takeItemFromTable();
    bitrate->takeItemFromTable();

    // Queued calls can still reach the cells, and their signals must not run the removed row's code
    disconnect(filterCell, nullptr, this, nullptr);
    disconnect(parentCell, nullptr, this, nullptr);
    disconnect(outputName, nullptr, this, nullptr);
    disconnect(status, nullptr, this, nullptr);
}

void OutputTableRow::updateRowId()
{
    auto rowId = QString("%1_%2_%3")
                     .arg(parentCell->item()->value().toString())
                     .arg(filterCell->item()->value().toString())
                     .arg(groupIndex);

    filterCell->item()->setRowId(rowId);
    parentCell->item()->setRowId(rowId);
    outputName->item()->setRowId(rowId);
    status->item()->setRowId(rowId);
    droppedFrames->item()->setRowId(rowId);
    megabytesSent->item()->setRowId(rowId);
    bitrate->item()->setRowId(rowId);
}

OutputTableCellItem *OutputTableRow::cellItem(int column) const
{
    switch (column) {
    case COLUMN_FILTER:
        return filterCell->item();
    case COLUMN_SOURCE:
        return parentCell->item();
    case COLUMN_OUTPUT:
        return outputName->item();
    case COLUMN_STATUS:
        return status->item();
    case COLUMN_DROP_FRAMES:
        return droppedFrames->item();
    case COLUMN_SENT_DATA_SIZE:
        return megabytesSent->item();
    case COLUMN_BIT_RATE:
        return bitrate->item();
    default:
        return nullptr;
    }
}

int OutputTableRow::outputOrder() const
{
    switch (outputType) {
    case ROW_OUTPUT_STREAMING:
        return (int)streamingIndex;
    case ROW_OUTPUT_RECORDING:
        return MAX_SERVICES;
    case ROW_OUTPUT_REPLAY_BUFFER:
        return MAX_SERVICES + 1;
    default:
        return MAX_SERVICES + 2;
    }
}

void OutputTableRow::setSortRank(int rank)
{
    filterCell->item()->setSortRank(rank);
    parentCell->item()->setSortRank(rank);
    outputName->item()->setSortRank(rank);
    status->item()->setSortRank(rank);
    droppedFrames->item()->setSortRank(rank);
    megabytesSent->item()->setSortRank(rank);
    bitrate->item()->setSortRank(rank);
}

//--- OutputTableCellItem class ---//

OutputTableCellItem::OutputTableCellItem(const QString &rowId, const QVariant &value) : QTableWidgetItem()
{
    setData(ItemRole::RowIdRole, rowId);
    setData(ItemRole::ValueRole, value);
}

bool OutputTableCellItem::operator<(const QTableWidgetItem &other) const
{
    return data(ItemRole::SortRankRole).toInt() < other.data(ItemRole::SortRankRole).toInt();
}

static void takeCellItemFromTable(OutputTableCellItem *item, std::unique_ptr<OutputTableCellItem> &ownedItem)
{
    if (ownedItem) {
        return;
    }

    if (auto table = item->tableWidget()) {
        table->takeItem(item->row(), item->column());
    }
    ownedItem.reset(item);
}

//--- LabelCell class ---//

LabelCell::LabelCell(const QString &rowId, QWidget *parent) : QLabel(parent), _item(new OutputTableCellItem(rowId, ""))
{
    setAlignment(Qt::AlignCenter);
}

LabelCell::LabelCell(const QString &rowId, const QString &textValue, QWidget *parent) : LabelCell(rowId, parent)
{
    setTextValue(textValue);
}

LabelCell::~LabelCell() {}

void LabelCell::setTextValue(const QString &textValue)
{
    setText(textValue);
    setValue(textValue);
}

void LabelCell::takeItemFromTable()
{
    takeCellItemFromTable(_item, ownedItem);
}

//--- FilterCell class ---//

FilterCell::FilterCell(const QString &rowId, const QString &textValue, obs_source_t *source, QWidget *parent)
    : QWidget(parent),
      _item(new OutputTableCellItem(rowId, "")),
      weakSource(obs_source_get_weak_source(source))
{
    setMinimumHeight(27);

    visibilityCheckbox = new QCheckBox(this);
    visibilityCheckbox->setProperty("visibilityCheckBox", true);      // Until OBS 30
    visibilityCheckbox->setProperty("class", "indicator-visibility"); // Since OBS 31
    visibilityCheckbox->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    visibilityCheckbox->setChecked(obs_source_enabled(source));
    visibilityCheckbox->setCursor(Qt::PointingHandCursor);

    connect(visibilityCheckbox, &QCheckBox::clicked, this, [this](bool visible) {
        OBSSourceAutoRelease contextSource = obs_weak_source_get_source(weakSource);
        if (contextSource) {
            obs_source_set_enabled(contextSource, visible);
        }
    });

    name = new QLabel(this);
    name->setTextFormat(Qt::PlainText);

    auto checkboxLayout = new QHBoxLayout();
    checkboxLayout->setContentsMargins(8, 0, 0, 0);
    checkboxLayout->addWidget(visibilityCheckbox);
    checkboxLayout->addWidget(name);
    setLayout(checkboxLayout);

    // Listen signal for filter update
    filterRenamedSignal.Connect(obs_source_get_signal_handler(source), "rename", FilterCell::onFilterRenamed, this);

    // Listen signal for filter enabled/disabled
    enableSignal.Connect(obs_source_get_signal_handler(source), "enable", FilterCell::onVisibilityChanged, this);

    setTextValue(textValue);
}

FilterCell::~FilterCell()
{
    filterRenamedSignal.Disconnect();
    enableSignal.Disconnect();
}

void FilterCell::setTextValue(const QString &textValue)
{
    name->setText(textValue);
    _item->setData(Qt::UserRole, textValue);
    emit renamed(textValue);
}

void FilterCell::takeItemFromTable()
{
    takeCellItemFromTable(_item, ownedItem);
}

void FilterCell::onFilterRenamed(void *data, calldata_t *cd)
{
    auto cell = static_cast<FilterCell *>(data);
    // OBS rename signals may fire from non-UI threads; marshal the QLabel
    // mutation (and the renamed signal cascade) onto the UI thread to keep
    // outputTableRows / Qt widgets touched only from the UI thread.
    QString newName = QString::fromUtf8(calldata_string(cd, "new_name"));
    QMetaObject::invokeMethod(
        cell, [cell, newName]() { cell->setTextValue(newName); }, Qt::QueuedConnection
    );
}

void FilterCell::onVisibilityChanged(void *data, calldata_t *cd)
{
    auto cell = static_cast<FilterCell *>(data);
    // OBS enable signals may fire from non-UI threads; marshal the QCheckBox
    // mutation onto the UI thread (Qt forbids QWidget state changes from
    // threads other than the GUI thread).
    auto enabled = calldata_bool(cd, "enabled");
    QMetaObject::invokeMethod(
        cell, [cell, enabled]() { cell->visibilityCheckbox->setChecked(enabled); }, Qt::QueuedConnection
    );
}

//--- ParentCell class ---//

ParentCell::ParentCell(const QString &rowId, const QString &textValue, QWidget *parent) : LabelCell(rowId, parent)
{
    // Markup as link
    setTextFormat(Qt::RichText);
    setCursor(Qt::PointingHandCursor);
    // A rich text label opens its own Copy menu; leave the context menu to the table
    setContextMenuPolicy(Qt::NoContextMenu);

    setTextValue(textValue);
}

void ParentCell::setTextValue(const QString &textValue)
{
    // Markup as link
    LabelCell::setValue(textValue);
    LabelCell::setText(QString("<u>%1</u>").arg(textValue));
    emit renamed(textValue);
}

void ParentCell::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        emit clicked();
    } else {
        event->ignore();
    }
}

//--- OutputCell class ---//

OutputCell::OutputCell(
    const QString &rowId, const QString &textValue, bool checked, RowOutputType _outputType, obs_source_t *_source,
    QWidget *parent
)
    : QWidget(parent),
      _item(new OutputTableCellItem(rowId, "")),
      outputType(_outputType),
      weakSource(obs_source_get_weak_source(_source))
{
    setMinimumHeight(27);

    outputToggleCheckbox = new QCheckBox(this);
    outputToggleCheckbox->setProperty("visibilityCheckBox", true);      // Until OBS 30
    outputToggleCheckbox->setProperty("class", "indicator-visibility"); // Since OBS 31
    outputToggleCheckbox->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    outputToggleCheckbox->setChecked(checked);
    outputToggleCheckbox->setCursor(Qt::PointingHandCursor);

    connect(outputToggleCheckbox, &QCheckBox::clicked, this, [this](bool value) { emit toggled(value); });

    // ROW_OUTPUT_NONE has no associated output to toggle
    if (outputType == ROW_OUTPUT_NONE) {
        outputToggleCheckbox->setVisible(false);
    }

    name = new QLabel(this);

    // Recording and Replay Buffer labels are clickable links to open the output folder
    if (outputType == ROW_OUTPUT_RECORDING || outputType == ROW_OUTPUT_REPLAY_BUFFER) {
        name->setTextFormat(Qt::RichText);
        name->setCursor(Qt::PointingHandCursor);
        // A rich text label opens its own Copy menu; leave the context menu to the table
        name->setContextMenuPolicy(Qt::NoContextMenu);
        name->installEventFilter(this);
    }

    auto checkboxLayout = new QHBoxLayout();
    checkboxLayout->setContentsMargins(0, 0, 0, 0);
    checkboxLayout->addWidget(outputToggleCheckbox);
    checkboxLayout->addWidget(name);
    setLayout(checkboxLayout);

    setTextValue(textValue);
}

OutputCell::~OutputCell() {}

void OutputCell::setTextValue(const QString &value)
{
    if (outputType == ROW_OUTPUT_RECORDING || outputType == ROW_OUTPUT_REPLAY_BUFFER) {
        name->setText(QString("<u>%1</u>").arg(value));
    } else {
        name->setText(value);
    }
    _item->setData(Qt::UserRole, value);
}

void OutputCell::takeItemFromTable()
{
    takeCellItemFromTable(_item, ownedItem);
}

void OutputCell::setChecked(bool checked)
{
    // Block signals to prevent re-entrant toggled() emission from programmatic updates.
    // Currently OutputCell::toggled is connected to QCheckBox::clicked (which is not emitted
    // by setChecked), but blockSignals provides defense against future signal changes.
    outputToggleCheckbox->blockSignals(true);
    outputToggleCheckbox->setChecked(checked);
    outputToggleCheckbox->blockSignals(false);
}

void OutputCell::openOutputFolder()
{
    OBSSourceAutoRelease source = obs_weak_source_get_source(weakSource);
    if (!source) {
        return;
    }
    // The strong reference above keeps info.destroy from running, so the filter stays alive here.
    auto *filter = BranchOutput::fromCallbackData(obs_obj_get_data(source));
    if (!filter) {
        return;
    }
    OBSDataAutoRelease settings = filter->getAppliedSettings();
    const char *path = nullptr;

    if (outputType == ROW_OUTPUT_RECORDING) {
        path = obs_data_get_bool(settings, "use_profile_recording_path")
                   ? getProfileRecordingPath(obs_frontend_get_profile_config())
                   : obs_data_get_string(settings, "path");
    } else if (outputType == ROW_OUTPUT_REPLAY_BUFFER) {
        path = obs_data_get_bool(settings, "replay_buffer_use_profile_path")
                   ? getProfileRecordingPath(obs_frontend_get_profile_config())
                   : obs_data_get_string(settings, "replay_buffer_path");
    }

    if (path) {
        obs_log(LOG_DEBUG, "path=%s", path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    }
}

bool OutputCell::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == name && event->type() == QEvent::MouseButtonPress) {
        auto mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::LeftButton) {
            openOutputFolder();
            return true;
        }
    }
    return QWidget::eventFilter(obj, event);
}

//--- StatusCell class ---//

StatusCell::StatusCell(const QString &rowId, const QString &textValue, QWidget *parent)
    : QWidget(parent),
      _item(new OutputTableCellItem(rowId, ""))
{
    streamingIcon = new QLabel(this);
    recordingIcon = new QLabel(this);
    recordingPausedIcon = new QLabel(this);
    replayBufferIcon = new QLabel(this);
    statusText = new QLabel(this);
    splitRecordingButton = new QToolButton(this);
    pauseRecordingButton = new QToolButton(this);
    unpauseRecordingButton = new QToolButton(this);
    addChapterToRecordingButton = new QToolButton(this);
    saveReplayBufferButton = new QToolButton(this);

    streamingIcon->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    streamingIcon->setPixmap(QPixmap(":/branch-output/images/streaming.svg").scaled(16, 16));
    streamingIcon->setVisible(false);

    recordingIcon->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    recordingIcon->setPixmap(QPixmap(":/branch-output/images/recording.svg").scaled(16, 16));
    recordingIcon->setVisible(false);

    recordingPausedIcon->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    recordingPausedIcon->setPixmap(QPixmap(":/branch-output/images/recording-paused.svg").scaled(16, 16));
    recordingPausedIcon->setVisible(false);

    replayBufferIcon->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    replayBufferIcon->setPixmap(QPixmap(":/branch-output/images/replay-buffering.svg").scaled(16, 16));
    replayBufferIcon->setVisible(false);

    splitRecordingButton->setIcon(QIcon(":/branch-output/images/scissors.svg"));
    splitRecordingButton->setVisible(false);

    pauseRecordingButton->setIcon(QIcon(":/branch-output/images/pause.svg"));
    pauseRecordingButton->setVisible(false);

    unpauseRecordingButton->setIcon(QIcon(":/branch-output/images/unpause.svg"));
    unpauseRecordingButton->setVisible(false);

    addChapterToRecordingButton->setIcon(QIcon(":/branch-output/images/chapter.svg"));
    addChapterToRecordingButton->setVisible(false);

    saveReplayBufferButton->setIcon(QIcon(":/branch-output/images/replay-save.svg"));
    saveReplayBufferButton->setVisible(false);

    connect(splitRecordingButton, &QToolButton::clicked, this, [this]() { emit splitRecordingButtonClicked(); });
    connect(pauseRecordingButton, &QToolButton::clicked, this, [this]() { emit pauseRecordingButtonClicked(); });
    connect(unpauseRecordingButton, &QToolButton::clicked, this, [this]() { emit unpauseRecordingButtonClicked(); });
    connect(addChapterToRecordingButton, &QToolButton::clicked, this, [this]() {
        emit addChapterToRecordingButtonClicked();
    });
    connect(saveReplayBufferButton, &QToolButton::clicked, this, [this]() { emit saveReplayBufferButtonClicked(); });

    auto layout = new QHBoxLayout();
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(streamingIcon);
    layout->addWidget(recordingIcon);
    layout->addWidget(recordingPausedIcon);
    layout->addWidget(replayBufferIcon);
    layout->addWidget(statusText);
    layout->addWidget(pauseRecordingButton);
    layout->addWidget(unpauseRecordingButton);
    layout->addWidget(splitRecordingButton);
    layout->addWidget(addChapterToRecordingButton);
    layout->addWidget(saveReplayBufferButton);
    layout->addSpacing(5);
    setLayout(layout);

    setTextValue(textValue);
}

StatusCell::~StatusCell()
{
    disconnect(this);
}

void StatusCell::setIconShow(StatusIcon show)
{
    switch (show) {
    case STATUS_ICON_NONE:
        streamingIcon->setVisible(false);
        recordingIcon->setVisible(false);
        recordingPausedIcon->setVisible(false);
        replayBufferIcon->setVisible(false);
        break;
    case STATUS_ICON_STREAMING:
        streamingIcon->setVisible(true);
        recordingIcon->setVisible(false);
        recordingPausedIcon->setVisible(false);
        replayBufferIcon->setVisible(false);
        break;
    case STATUS_ICON_RECORDING:
        streamingIcon->setVisible(false);
        recordingIcon->setVisible(true);
        recordingPausedIcon->setVisible(false);
        replayBufferIcon->setVisible(false);
        break;
    case STATUS_ICON_RECORDING_PAUSED:
        streamingIcon->setVisible(false);
        recordingIcon->setVisible(false);
        recordingPausedIcon->setVisible(true);
        replayBufferIcon->setVisible(false);
        break;
    case STATUS_ICON_REPLAY_BUFFER:
        streamingIcon->setVisible(false);
        recordingIcon->setVisible(false);
        recordingPausedIcon->setVisible(false);
        replayBufferIcon->setVisible(true);
        break;
    }
}

void StatusCell::setTextValue(const QString &textValue)
{
    statusText->setText(textValue);
    _item->setData(Qt::UserRole, textValue);
}

void StatusCell::takeItemFromTable()
{
    takeCellItemFromTable(_item, ownedItem);
}

// Snapshot reflects the last state seen by the UI thread; it may lag live OBS
// state until the next rename signal, add/remove event, or UUID refresh on a
// scene collection change is processed.
// Built from the rows' own copies only: this runs from removeOutput(), where the
// output QObject and its obs_source_t may already be freed, so it must not
// dereference row->branchOutput or call libobs.
QList<BranchOutputInfo> BranchOutputStatusDock::buildOutputListSnapshot() const
{
    QList<BranchOutputInfo> list;

    foreach (auto row, outputTableRows) {
        // addOutput() creates exactly one row with groupIndex 0 per output
        if (row->groupIndex != 0) {
            continue;
        }

        // The filter had no parent when the row was created or its UUIDs were last refreshed
        if (row->info.isFilter && row->info.sourceUuid.isEmpty()) {
            continue;
        }

        list.append(row->info);
    }

    return list;
}

void BranchOutputStatusDock::publishOutputListSnapshot()
{
    ::publishOutputListSnapshot(buildOutputListSnapshot());
}

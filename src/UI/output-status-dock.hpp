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

#pragma once

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs.hpp>

#include <atomic>
#include <memory>

#include <QFrame>
#include <QPointer>
#include <QList>
#include <QTimer>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QLabel>
#include <QComboBox>
#include <QToolButton>
#include <QCheckBox>
#include <QStyledItemDelegate>
#include <QPersistentModelIndex>

#include "../utils.hpp"

class QListWidget;
class QString;
class BranchOutput;
class OutputTableRow;

Q_MOC_INCLUDE("branch-output.hpp")

enum RowOutputType {
    ROW_OUTPUT_NONE = 0,
    ROW_OUTPUT_STREAMING = 1,
    ROW_OUTPUT_RECORDING = 2,
    ROW_OUTPUT_REPLAY_BUFFER = 3,
};

struct OutputRowKey {
    RowOutputType outputType;
    size_t streamingIndex; // 0 unless outputType is ROW_OUTPUT_STREAMING

    bool operator==(const OutputRowKey &other) const
    {
        return outputType == other.outputType && streamingIndex == other.streamingIndex;
    }
};

struct BranchOutputInfo {
    bool isFilter = false; // false: Program Output
    QString sourceName;    // filter: parent source name; Program Output: the dock's input column text
    QString sourceUuid;    // filter: parent source UUID; Program Output: empty
    QString outputName;    // context source name (filter name or Program Output name)
    QString outputUuid;    // context source UUID (filter UUID or Program Output private source UUID)
};

class OutputTableCellItem : public QTableWidgetItem {
    enum ItemRole {
        ValueRole = Qt::UserRole,
        RowIdRole,
        SortRankRole,
    };

public:
    explicit OutputTableCellItem(const QString &rowId, const QVariant &value);
    ~OutputTableCellItem() {}

    bool operator<(const QTableWidgetItem &other) const override;
    inline void setSortRank(int rank) { setData(SortRankRole, rank); }
    inline void setRowId(const QString &id) { setData(RowIdRole, id); }
    inline QString rowId() const { return data(RowIdRole).toString(); }
    inline QVariant value() const { return data(ValueRole); }
};

class LabelCell : public QLabel {
    Q_OBJECT

    OutputTableCellItem *_item;
    std::unique_ptr<OutputTableCellItem> ownedItem; // Holds _item once taken from the table

public:
    explicit LabelCell(const QString &rowId, QWidget *parent = (QWidget *)nullptr);
    explicit LabelCell(const QString &rowId, const QString &textValue, QWidget *parent = (QWidget *)nullptr);
    ~LabelCell();

    inline void setTextValue(const QString &textValue);
    // For the statistics cells, which always hold a double sort value: -1.0 when the text is empty
    inline void setTextValue(const QString &textValue, double sortValue)
    {
        setText(textValue);
        setValue(sortValue);
    }
    inline void setValue(const QVariant &value) { _item->setData(Qt::UserRole, value); }
    inline OutputTableCellItem *item() const { return _item; }
    void takeItemFromTable();
};

class FilterCell : public QWidget {
    Q_OBJECT

    OutputTableCellItem *_item;
    std::unique_ptr<OutputTableCellItem> ownedItem; // Holds _item once taken from the table
    QCheckBox *visibilityCheckbox;
    QLabel *name;
    OBSWeakSourceAutoRelease weakSource;

    OBSSignal enableSignal;
    OBSSignal filterRenamedSignal;

    static void onVisibilityChanged(void *data, calldata_t *cd);
    static void onFilterRenamed(void *data, calldata_t *cd);

signals:
    void renamed(const QString &newName);

public:
    explicit FilterCell(
        const QString &rowId, const QString &textValue, obs_source_t *_source, QWidget *parent = (QWidget *)nullptr
    );
    ~FilterCell();

    void setTextValue(const QString &value);
    inline bool isVisibilityChecked() const { return visibilityCheckbox->isChecked(); }
    inline OutputTableCellItem *item() const { return _item; }
    void takeItemFromTable();
};

class ParentCell : public LabelCell {
    Q_OBJECT

protected:
    void mousePressEvent(QMouseEvent *event) override;

signals:
    void renamed(const QString &newName);
    void clicked();

public:
    explicit ParentCell(const QString &rowId, const QString &textValue, QWidget *parent = (QWidget *)nullptr);

    void setTextValue(const QString &value);
};

class OutputCell : public QWidget {
    Q_OBJECT

    OutputTableCellItem *_item;
    std::unique_ptr<OutputTableCellItem> ownedItem; // Holds _item once taken from the table
    QCheckBox *outputToggleCheckbox;
    QLabel *name;
    RowOutputType outputType;
    OBSWeakSourceAutoRelease weakSource; // filter source for folder opening (recording/replay buffer)

    void openOutputFolder();

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

signals:
    void toggled(bool checked);

public:
    explicit OutputCell(
        const QString &rowId, const QString &textValue, bool checked, RowOutputType outputType,
        obs_source_t *source = nullptr, QWidget *parent = nullptr
    );
    ~OutputCell();

    void setTextValue(const QString &value);
    void setChecked(bool checked);
    inline bool isChecked() const { return outputToggleCheckbox->isChecked(); }
    inline OutputTableCellItem *item() const { return _item; }
    void takeItemFromTable();
};

class StatusCell : public QWidget {
    Q_OBJECT

    OutputTableCellItem *_item;
    std::unique_ptr<OutputTableCellItem> ownedItem; // Holds _item once taken from the table
    QLabel *streamingIcon;
    QLabel *recordingIcon;
    QLabel *recordingPausedIcon;
    QLabel *replayBufferIcon;
    QLabel *statusText;
    QToolButton *splitRecordingButton;
    QToolButton *pauseRecordingButton;
    QToolButton *unpauseRecordingButton;
    QToolButton *addChapterToRecordingButton;
    QToolButton *saveReplayBufferButton;

signals:
    void splitRecordingButtonClicked();
    void pauseRecordingButtonClicked();
    void unpauseRecordingButtonClicked();
    void addChapterToRecordingButtonClicked();
    void saveReplayBufferButtonClicked();

public:
    enum StatusIcon {
        STATUS_ICON_NONE,
        STATUS_ICON_STREAMING,
        STATUS_ICON_RECORDING,
        STATUS_ICON_RECORDING_PAUSED,
        STATUS_ICON_REPLAY_BUFFER,
    };

    explicit StatusCell(const QString &rowId, const QString &textValue, QWidget *parent = (QWidget *)nullptr);
    ~StatusCell();

    void setIconShow(StatusIcon showIcon);

    void setTextValue(const QString &textValue);
    inline void setTheme(const QString &id, const QString &classes) { setThemeID(statusText, id, classes); };
    inline void setSplitRecordingButtonShow(bool show) { splitRecordingButton->setVisible(show); };
    inline bool isSplitRecordingButtonShow() const { return splitRecordingButton->isVisible(); };
    inline void setPauseRecordingButtonShow(bool show) { pauseRecordingButton->setVisible(show); };
    inline bool isPauseRecordingButtonShow() const { return pauseRecordingButton->isVisible(); };
    inline void setUnpauseRecordingButtonShow(bool show) { unpauseRecordingButton->setVisible(show); };
    inline bool isUnpauseRecordingButtonShow() const { return unpauseRecordingButton->isVisible(); };
    inline void setAddChapterToRecordingButtonShow(bool show) { addChapterToRecordingButton->setVisible(show); };
    inline bool isAddChapterToRecordingButtonShow() const { return addChapterToRecordingButton->isVisible(); };
    inline void setSaveReplayBufferButtonShow(bool show) { saveReplayBufferButton->setVisible(show); };
    inline bool isSaveReplayBufferButtonShow() const { return saveReplayBufferButton->isVisible(); };
    inline OutputTableCellItem *item() const { return _item; }
    void takeItemFromTable();
};

// Q_OBJECT gives this class its own class name, which the accessibility factory matches.
class OutputStatusTable : public QTableWidget {
    Q_OBJECT

public:
    explicit OutputStatusTable(QWidget *parent = nullptr) : QTableWidget(parent) {}

    bool isSorted(int column, Qt::SortOrder order) const;

    static void installAccessibilityFactory();
    static void removeAccessibilityFactory();
};

class OutputTableRowDelegate : public QStyledItemDelegate {
    Q_OBJECT

    QTableWidget *table;
    QListWidget *styleReference;
    int hoveredRow = -1;
    QPersistentModelIndex selectedIndex;

    void updateRow(int row);

public:
    explicit OutputTableRowDelegate(QTableWidget *table);

    inline int getHoveredRow() const { return hoveredRow; }
    void setHoveredRow(int row);
    void setSelectedRow(int row);

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};

class BranchOutputStatusDock : public QFrame {
    Q_OBJECT

    friend class OutputTableRow;

    QIcon ascendingIcon;
    QIcon descendingIcon;

    QTimer timer;
    OutputStatusTable *outputTable = nullptr;
    OutputTableRowDelegate *rowDelegate = nullptr;
    // Invariant: touched only from the Qt UI thread; no mutex is needed.
    // Cross-thread callers use QMetaObject::invokeMethod with QueuedConnection.
    // Same-thread calls (e.g. removeOutput from the update() timer slot) also
    // exist and are intentional.
    QList<OutputTableRow *> outputTableRows;
    QToolButton *addButton = nullptr;
    QLabel *applyToAllLabel = nullptr;
    QToolButton *enableAllButton = nullptr;
    QToolButton *disableAllButton = nullptr;
    QToolButton *splitRecordingAllButton = nullptr;
    QToolButton *pauseRecordingAllButton = nullptr;
    QToolButton *unpauseRecordingAllButton = nullptr;
    QToolButton *addChapterToRecordingAllButton = nullptr;
    QToolButton *saveReplayBufferAllButton = nullptr;
    QLabel *interlockLabel = nullptr;
    QComboBox *interlockComboBox = nullptr;
    // QComboBox mirror so getInterlockType() can be called from non-UI threads
    // (e.g. the BranchOutput interval timer slot, whose thread affinity
    // follows addCallback's caller). Updated on the UI thread whenever the
    // combo selection changes or settings are applied.
    std::atomic<int> interlockTypeAtomic;
    OBSSignal sourceAddedSignal;
    obs_hotkey_id enableAllHotkey;
    obs_hotkey_id disableAllHotkey;
    obs_hotkey_id splitRecordingAllHotkey;
    obs_hotkey_id pauseRecordingAllHotkey;
    obs_hotkey_id unpauseRecordingAllHotkey;
    obs_hotkey_id addChapterToRecordingAllHotkey;
    obs_hotkey_id saveReplayBufferAllHotkey;
    int resetColumnIndex;
    int sortingColumnIndex;
    Qt::SortOrder sortingOrder;

    void update();
    void addRow(BranchOutput *output, size_t streamingIndex, RowOutputType outputType, size_t groupIndex = 0);
    // The rows addOutput() creates for the output, in groupIndex order
    QList<OutputRowKey> listRowKeys(BranchOutput *output);
    void addOutput(obs_weak_source_t *contextWeak);
    void updateOutputToggles(BranchOutput *output);
    void refreshOutputUuids();
    QList<BranchOutputInfo> buildOutputListSnapshot() const;
    void publishOutputListSnapshot();
    void applyEnableAllButtonEnabled();
    void applyDisableAllButtonEnabled();
    void applySplitRecordingAllButtonEnabled();
    void applyPauseRecordingAllButtonEnabled();
    void applyUnpauseRecordingAllButtonEnabled();
    void applyAddChapterToRecordingAllButtonEnabled();
    void applySaveReplayBufferAllButtonEnabled();
    void saveSettings();
    void loadSettings();
    void loadHotkeys();
    void applySettings(obs_data_t *settings);
    void showAddMenu();
    void addBranchOutputFilter(obs_source_t *target);
    void renameProgram(obs_weak_source_t *weak, const QString &currentName);
    void removeProgram(obs_weak_source_t *weak, const QString &currentName);
    bool isProgramNameUsed(const QString &filterName, obs_source_t *except) const;
    void showWarning(const QString &title, const QString &text);
    int rowUnderPointer() const;
    void retargetHoveredRow();
    void resyncHoveredRow();
    // Negative when a goes above b, positive when below, 0 when they tie
    int compareRows(const OutputTableRow *a, const OutputTableRow *b) const;

    static void onOBSFrontendEvent(enum obs_frontend_event event, void *param);
    static void onEanbleAllHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onDisableAllHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onSplitRecordingAllHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onPauseRecordingAllHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onUnpauseRecordingAllHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onAddChapterToRecordingAllHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onSaveReplayBufferAllHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);

signals:
    void addProgramRequested();
    void renameProgramRequested(const QString &uuid, const QString &newName);
    void removeProgramRequested(const QString &uuid);

private slots:
    void onHeaderPressed(int index);
    void onTableContextMenuRequested(const QPoint &pos);
    void onOutputUserEnabledChanged();
    void onOutputDestroyed(QObject *obj);

protected:
    virtual void showEvent(QShowEvent *event) override;
    virtual void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

public:
    explicit BranchOutputStatusDock(QWidget *parent = (QWidget *)nullptr);
    ~BranchOutputStatusDock();

    // Callable from any thread while contextSource is alive
    void queueAddOutput(obs_source_t *contextSource);
    // UI thread only. Rebuilds the rows of the output when they differ from its listed output types.
    // Creates no row for an output that has none.
    void syncOutputRows(obs_weak_source_t *contextWeak);

public slots:
    void removeOutput(BranchOutput *output);
    void setEabnleAll(bool enabled);
    void splitRecordingAll();
    void pauseRecordingAll();
    void unpauseRecordingAll();
    void addChapterToRecordingAll();
    void saveReplayBufferAll();
    void resetStatsAll();
    void sort();

    inline int getInterlockType() const { return interlockTypeAtomic.load(std::memory_order_relaxed); };
};

class OutputTableRow : public QObject {
    Q_OBJECT

    friend class BranchOutputStatusDock;

    // Invariant: while a row is listed in outputTableRows, its output QObject is
    // alive (addOutput() removes the rows on QObject::destroyed). The output's
    // context obs_source_t may already be released, so rows keep their own copies
    // of the identifying data below. Touched only from the Qt UI thread.
    BranchOutput *branchOutput;
    BranchOutputInfo info;
    OBSWeakSourceAutoRelease contextWeak;
    FilterCell *filterCell;
    ParentCell *parentCell;
    OutputCell *outputName;
    StatusCell *status;
    LabelCell *droppedFrames;
    LabelCell *megabytesSent;
    LabelCell *bitrate;

    RowOutputType outputType;
    size_t streamingIndex;
    size_t groupIndex;

    uint64_t lastBytesSent = 0;
    uint64_t lastBytesSentTime = 0;

    // Reset baselines: zero, or taken from the run whose start count is baselineStartCount
    // (first_total / first_dropped) or baselineBytesStartCount (first_bytes)
    int first_total = 0;
    int first_dropped = 0;
    uint64_t first_bytes = 0;
    uint64_t baselineStartCount = 0;
    uint64_t baselineBytesStartCount = 0;

    uint64_t currentStartCount() const;
    uint64_t currentBytesStartCount() const;
    void update();
    void updateOutputToggle();
    void reset();
    void clearStats();
    void splitRecording();
    void pauseRecording();
    void unpauseRecording();
    void addChapterToRecording();
    void openSettings();
    bool refreshUuids();
    void updateRowId();
    void detachFromTable();
    OutputTableCellItem *cellItem(int column) const;
    int outputOrder() const;
    void setSortRank(int rank);

    long double kbps = 0.0l;

public:
    explicit OutputTableRow(
        int row, BranchOutput *branchOutput, size_t streamingIndex, RowOutputType outputType, size_t groupIndex,
        BranchOutputStatusDock *parent = nullptr
    );
    ~OutputTableRow();
};

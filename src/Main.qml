pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win

    width: 1020
    height: 660
    minimumWidth: 700
    minimumHeight: 575
    visible: true
    title: qsTr("Anzeigeeinstellungen")
    color: "#101216"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    component DesktopButton: Button {
        id: control
        property bool destructive: false

        contentItem: Label {
            text: control.text
            textFormat: Text.PlainText
            font: control.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: !control.enabled ? win.muted
                   : control.destructive ? win.warning
                   : control.highlighted ? theme.accentForeground : win.foreground
        }

        background: Rectangle {
            implicitWidth: 76
            implicitHeight: 38
            radius: theme.radius
            border.width: control.visualFocus ? 2 : 0
            border.color: control.highlighted ? theme.accentForeground : theme.accent
            color: {
                if (!control.enabled)
                    return control.flat ? "transparent" : "#242a32"
                if (control.highlighted)
                    return control.down ? Qt.darker(theme.accent, 1.16) : theme.accent
                if (control.down)
                    return "#3b4655"
                if (control.hovered || control.visualFocus)
                    return "#303946"
                return control.flat ? "transparent" : "#262e38"
            }
        }
    }

    component DesktopDialog: Dialog {
        focus: true
        Material.elevation: 0
        Material.roundedScale: theme.radius
        Overlay.modal: Rectangle { color: "#99000000" }
    }

    readonly property color foreground: "#eef0f4"
    readonly property color muted: "#aeb5c0"
    readonly property color outline: "#3d4652"
    readonly property color surface: "#181c22"
    readonly property color viewportColor: "#11151b"
    readonly property color warning: "#ffb8ad"

    readonly property bool editing: backend.editingProfile !== ""
    readonly property bool ready: backend.phase === "idle"
    readonly property var profiles: backend.profiles
    readonly property var profileOptions: [{ text: qsTr("Standard"), value: "" }].concat(
        profiles.map(profile => ({ text: profile.name, value: profile.id })))
    readonly property var monitorItems: backend.monitors
    readonly property var activeMonitors: monitorItems.filter(function(monitor) {
        return !monitor.disabled && !monitor.mirrored
            && monitor.logicalWidth > 0 && monitor.logicalHeight > 0
    })
    readonly property var selectedMonitor: monitorForSelection()
    readonly property bool interactive: ready && (editing || backend.available)
    readonly property bool canApply: interactive && backend.canApply
    readonly property bool modalOpen: previewDialog.visible || discardDialog.visible || helpDialog.visible
        || profileManager.visible || nameDialog.visible || deleteDialog.visible || importDialog.visible

    property string selectedName: ""
    property var canvasNames: []
    property var afterDiscard: null
    property bool quitAfterRevert: false
    property bool allowClose: false

    function monitorForSelection() {
        const selected = monitorByName(selectedName)
        if (selected)
            return selected
        for (const monitor of monitorItems) {
            if (monitor.editable)
                return monitor
        }
        return monitorItems.length ? monitorItems[0] : null
    }

    function monitorByName(name) {
        return monitorItems.find(monitor => monitor.name === name)
    }

    function profileById(id) {
        return profiles.find(profile => profile.id === id)
    }

    onActiveMonitorsChanged: {
        // Keep focused tiles alive when only a position or a mode changes.
        const names = activeMonitors.map(monitor => monitor.name)
        if (names.join("\n") !== canvasNames.join("\n")) {
            if (diagram)
                diagram.dragging = ""
            canvasNames = names
        }
    }

    function valueIndex(options, value) {
        for (let index = 0; index < options.length; ++index) {
            if (options[index].value === value)
                return index
        }
        return -1
    }

    function confirmDiscard(action) {
        if (backend.dirty) {
            afterDiscard = action
            discardDialog.open()
        } else if (action) {
            action()
        }
    }

    function discardDraft() {
        const action = afterDiscard
        afterDiscard = null
        backend.discard()
        if (action)
            action()
    }

    function requestProfile(profile) {
        if (profile !== backend.profile)
            confirmDiscard(() => backend.switchProfile(profile))
    }

    function openEditor(profile) {
        confirmDiscard(function() {
            if (backend.editProfile(profile))
                profileManager.close()
            else
                profileManager.actionFailed = true
        })
    }

    function leaveEditor() {
        confirmDiscard(function() {
            if (backend.closeEditor())
                profileManager.open()
        })
    }

    function openLegacyImport() {
        confirmDiscard(() => importDialog.open())
    }

    function applyArrangement() {
        if (editing)
            backend.saveProfile()
        else
            backend.apply()
    }

    function visibleStatus() {
        switch (backend.phase) {
        case "loading":
            return qsTr("Monitore werden geladen …")
        case "applying":
            return qsTr("Anzeige wird umgeschaltet …")
        case "saving":
            return qsTr("Profil wird gespeichert …")
        case "switching":
            return qsTr("Profil wird gewechselt …")
        case "reverting":
            return qsTr("Anzeige wird zurückgesetzt …")
        default:
            return backend.message
        }
    }

    function canvasHasFocus() {
        if (!activeFocusItem)
            return true
        for (let focused = activeFocusItem; focused; focused = focused.parent) {
            if (focused === diagram)
                return true
        }
        return false
    }

    onClosing: function(event) {
        if (allowClose)
            return
        if (backend.phase === "applying" || backend.phase === "preview") {
            event.accepted = false
            quitAfterRevert = true
            backend.revert()
        } else if (backend.phase === "saving" || backend.phase === "reverting"
                   || backend.phase === "switching") {
            event.accepted = false
            quitAfterRevert = true
        } else if (backend.dirty) {
            event.accepted = false
            confirmDiscard(function() {
                win.allowClose = true
                win.close()
            })
        }
    }

    Connections {
        target: backend

        function onPhaseChanged() {
            if (win.quitAfterRevert && backend.phase === "idle") {
                win.allowClose = true
                win.close()
            }
        }
    }

    Shortcut {
        sequence: "?"
        context: Qt.ApplicationShortcut
        enabled: !win.modalOpen || helpDialog.visible
        onActivated: helpDialog.visible ? helpDialog.close() : helpDialog.open()
    }

    Shortcut {
        sequence: "Q"
        context: Qt.ApplicationShortcut
        enabled: !win.modalOpen
        onActivated: win.close()
    }

    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: win.canApply && !win.modalOpen && win.canvasHasFocus()
        onActivated: win.applyArrangement()
    }

    Shortcut {
        sequences: [StandardKey.Undo]
        context: Qt.ApplicationShortcut
        enabled: win.interactive && backend.canUndo && !win.modalOpen
        onActivated: backend.undo()
    }

    Shortcut {
        sequences: [StandardKey.Redo]
        context: Qt.ApplicationShortcut
        enabled: win.interactive && backend.canRedo && !win.modalOpen
        onActivated: backend.redo()
    }

    Shortcut {
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        enabled: backend.phase === "preview"
        onActivated: backend.revert()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 15
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: win.editing ? qsTr("Profil bearbeiten · %1").arg(backend.editingName) : win.title
                textFormat: Text.PlainText
                color: win.foreground
                font.pixelSize: win.width < 800 ? 20 : 24
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            Label {
                visible: !win.editing
                text: backend.targetProfileName ? qsTr("Vorschau")
                      : win.profiles.length ? qsTr("Profil") : qsTr("Keine Profile")
                color: win.muted
            }

            ComboBox {
                id: profilePicker
                objectName: "profilePicker"

                Layout.preferredWidth: win.width < 800 ? 130 : 149
                Layout.preferredHeight: 44
                visible: !win.editing && win.profiles.length > 0 && !backend.targetProfileName
                enabled: win.interactive
                model: win.profileOptions
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Aktives Profil")
                currentIndex: win.valueIndex(win.profileOptions, backend.profile)

                contentItem: Label {
                    leftPadding: 12
                    text: profilePicker.displayText
                    textFormat: Text.PlainText
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }

                delegate: ItemDelegate {
                    id: profileChoice
                    required property var modelData
                    required property int index

                    width: profilePicker.width
                    text: modelData.text
                    highlighted: profilePicker.highlightedIndex === index

                    contentItem: Label {
                        text: profileChoice.text
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                onActivated: function(index) {
                    const targetId = valueAt(index)
                    // The picker reflects the committed profile until the preview is kept.
                    currentIndex = Qt.binding(() => win.valueIndex(win.profileOptions, backend.profile))
                    win.requestProfile(targetId)
                }
            }

            Label {
                Layout.maximumWidth: 150
                visible: !win.editing && !!backend.targetProfileName
                text: backend.targetProfileName
                textFormat: Text.PlainText
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            DesktopButton {
                objectName: "createFirstProfile"
                visible: !win.editing && !win.profiles.length && !backend.targetProfileName
                text: backend.legacyAvailable ? qsTr("Alte Profile importieren") : qsTr("Profil anlegen")
                highlighted: true
                enabled: win.ready && (backend.available || backend.legacyAvailable)
                onClicked: {
                    if (backend.legacyAvailable)
                        win.openLegacyImport()
                    else
                        nameDialog.present("create", "", "")
                }
            }

            DesktopButton {
                objectName: "openProfileManager"
                visible: !win.editing && !backend.targetProfileName
                    && (win.profiles.length > 0 || backend.legacyAvailable)
                enabled: win.ready
                text: qsTr("Profile verwalten")
                onClicked: profileManager.open()
            }

            DesktopButton {
                objectName: "leaveProfileEditor"
                visible: win.editing
                enabled: win.ready
                text: qsTr("Zur Profilverwaltung")
                onClicked: win.leaveEditor()
            }

            ToolButton {
                text: "?"
                Accessible.name: qsTr("Tastenkürzel")
                ToolTip.visible: hovered
                ToolTip.text: Accessible.name
                onClicked: helpDialog.open()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 14

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 330
                color: win.surface
                radius: theme.radius
                border.color: win.outline

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 14
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true

                        Label {
                            Layout.fillWidth: true
                            text: win.editing ? qsTr("Gespeicherte Anordnung") : qsTr("Anordnung")
                            color: win.foreground
                            font.pixelSize: 17
                            font.weight: Font.DemiBold
                        }

                        DesktopButton {
                            objectName: "identifyButton"
                            text: qsTr("Monitore identifizieren")
                            visible: !win.editing
                            enabled: win.interactive && win.activeMonitors.length > 0
                            onClicked: backend.identify()
                        }
                    }

                    Rectangle {
                        id: diagram

                        objectName: "monitorDiagram"
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        LayoutMirroring.enabled: false
                        clip: true
                        color: win.viewportColor
                        radius: theme.radius
                        border.color: win.outline

                        readonly property var bounds: layoutBounds()
                        readonly property real fittedScale: Math.min(
                            Math.max(1, width - 18) / bounds.width,
                            Math.max(1, height - 18) / bounds.height)
                        readonly property real fittedLeft: (width - bounds.width * fittedScale) / 2
                            - bounds.x * fittedScale
                        readonly property real fittedTop: (height - bounds.height * fittedScale) / 2
                            - bounds.y * fittedScale

                        property string dragging: ""
                        property real dragScale: 1
                        property real dragLeft: 0
                        property real dragTop: 0
                        readonly property real viewScale: dragging ? dragScale : fittedScale
                        readonly property real viewLeft: dragging ? dragLeft : fittedLeft
                        readonly property real viewTop: dragging ? dragTop : fittedTop

                        function layoutBounds() {
                            if (!win.activeMonitors.length)
                                return Qt.rect(0, 0, 1, 1)

                            let left = Infinity
                            let top = Infinity
                            let right = -Infinity
                            let bottom = -Infinity
                            let widest = 0
                            let tallest = 0
                            for (const monitor of win.activeMonitors) {
                                left = Math.min(left, monitor.x)
                                top = Math.min(top, monitor.y)
                                right = Math.max(right, monitor.x + monitor.logicalWidth)
                                bottom = Math.max(bottom, monitor.y + monitor.logicalHeight)
                                widest = Math.max(widest, monitor.logicalWidth)
                                tallest = Math.max(tallest, monitor.logicalHeight)
                            }

                            // Keep room for a screen at each outside edge of the arrangement.
                            return Qt.rect(left - widest, top - tallest,
                                           right - left + 2 * widest, bottom - top + 2 * tallest)
                        }

                        function beginDrag(name) {
                            dragScale = fittedScale
                            dragLeft = fittedLeft
                            dragTop = fittedTop
                            dragging = name
                        }

                        Canvas {
                            anchors.fill: parent
                            visible: win.activeMonitors.length > 0
                            opacity: 0.6
                            onWidthChanged: requestPaint()
                            onHeightChanged: requestPaint()

                            onPaint: {
                                const painter = getContext("2d")
                                painter.clearRect(0, 0, width, height)
                                painter.fillStyle = "#2d3641"
                                for (let x = 14; x < width; x += 16) {
                                    for (let y = 14; y < height; y += 16)
                                        painter.fillRect(x, y, 1, 1)
                                }
                            }
                        }

                        Label {
                            anchors.centerIn: parent
                            width: Math.max(1, parent.width - 24)
                            visible: !win.activeMonitors.length
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: win.muted
                            text: backend.phase === "loading"
                                  ? qsTr("Monitore werden geladen …")
                                  : qsTr("Keine aktiven Monitore")
                        }

                        Repeater {
                            model: win.canvasNames

                            Rectangle {
                                id: tile
                                required property string modelData

                                readonly property var monitor: win.monitorByName(modelData) || ({
                                    x: 0, y: 0, logicalWidth: 0, logicalHeight: 0, editable: false,
                                    number: "", model: ""
                                })

                                readonly property bool selected: win.selectedMonitor !== null
                                    && win.selectedMonitor.name === modelData
                                readonly property bool movable: monitor.editable && win.interactive
                                readonly property bool disconnected: win.editing && monitor.connected === false
                                readonly property string connectorName: monitor.connector || modelData
                                property real deltaX: 0
                                property real deltaY: 0

                                objectName: "monitorTile-" + modelData
                                activeFocusOnTab: true
                                z: diagram.dragging === modelData ? 3 : (selected ? 2 : 1)
                                x: diagram.viewLeft + (monitor.x + deltaX) * diagram.viewScale
                                y: diagram.viewTop + (monitor.y + deltaY) * diagram.viewScale
                                width: monitor.logicalWidth * diagram.viewScale
                                height: monitor.logicalHeight * diagram.viewScale
                                radius: Math.min(theme.radius, width / 4, height / 4)
                                color: selected ? Qt.tint("#242b34", Qt.alpha(theme.accent, 0.15)) : "#242b34"
                                border.color: selected || activeFocus ? theme.accent : "#627082"
                                border.width: disconnected ? 0 : (selected || activeFocus ? 2 : 1)
                                clip: true
                                ToolTip.visible: pointer.containsMouse && !pointer.pressed && !connector.visible
                                ToolTip.delay: 450
                                ToolTip.text: connectorName

                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Monitor %1, %2").arg(monitor.number)
                                    .arg(monitor.model || connectorName)
                                Accessible.description: disconnected
                                    ? qsTr("%1 · Nicht verbunden").arg(connectorName) : connectorName
                                Accessible.onPressAction: tile.forceActiveFocus()

                                onActiveFocusChanged: {
                                    if (activeFocus)
                                        win.selectedName = modelData
                                }

                                Canvas {
                                    anchors.fill: parent
                                    visible: tile.disconnected
                                    readonly property color strokeColor: tile.border.color
                                    readonly property int strokeWidth: tile.selected || tile.activeFocus ? 2 : 1
                                    onStrokeColorChanged: requestPaint()
                                    onStrokeWidthChanged: requestPaint()
                                    onVisibleChanged: requestPaint()
                                    onWidthChanged: requestPaint()
                                    onHeightChanged: requestPaint()
                                    onPaint: {
                                        const context = getContext("2d")
                                        context.clearRect(0, 0, width, height)
                                        context.strokeStyle = strokeColor
                                        context.lineWidth = strokeWidth
                                        context.setLineDash([4, 3])
                                        context.strokeRect(strokeWidth / 2, strokeWidth / 2,
                                                           width - strokeWidth, height - strokeWidth)
                                    }
                                }

                                Keys.onPressed: function(event) {
                                    if (!movable || win.modalOpen)
                                        return
                                    const step = event.modifiers & Qt.ShiftModifier ? 10 : 1
                                    let x = monitor.x
                                    let y = monitor.y
                                    switch (event.key) {
                                    case Qt.Key_Left:
                                        x -= step
                                        break
                                    case Qt.Key_Right:
                                        x += step
                                        break
                                    case Qt.Key_Up:
                                        y -= step
                                        break
                                    case Qt.Key_Down:
                                        y += step
                                        break
                                    default:
                                        return
                                    }
                                    event.accepted = true
                                    backend.moveMonitor(modelData, x, y, 0)
                                }

                                Column {
                                    id: tileLabels

                                    readonly property bool compact: tile.height < 38
                                    anchors.centerIn: parent
                                    width: Math.max(0, tile.width - 6)
                                    spacing: connector.visible ? (compact ? 1 : 2) : 0

                                    Rectangle {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        visible: width >= 10
                                        width: Math.max(0, Math.min(34, tileLabels.width,
                                            tile.height - (tileLabels.compact ? 2 : 6)
                                            - (connector.visible ? connector.implicitHeight + tileLabels.spacing : 0)))
                                        height: width
                                        radius: Math.min(theme.radius, width / 2)
                                        color: tile.selected ? theme.accent : "#3e4b59"

                                        Label {
                                            anchors.centerIn: parent
                                            text: tile.monitor.number
                                            color: tile.selected ? theme.accentForeground : win.foreground
                                            font.pixelSize: Math.max(1, Math.min(19, parent.width - 2))
                                            font.weight: Font.DemiBold
                                        }
                                    }

                                    Label {
                                        id: connector

                                        objectName: "monitorConnector-" + tile.modelData
                                        width: tileLabels.width
                                        visible: width >= 30 && tile.height >= implicitHeight + (tileLabels.compact ? 13 : 20)
                                        horizontalAlignment: Text.AlignHCenter
                                        elide: Text.ElideMiddle
                                        color: win.foreground
                                        font.pixelSize: tileLabels.compact ? 9 : 11
                                        text: tile.connectorName
                                        textFormat: Text.PlainText
                                    }
                                }

                                MouseArea {
                                    id: pointer
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    preventStealing: true
                                    cursorShape: tile.movable
                                        ? (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
                                        : Qt.ArrowCursor

                                    property point startPoint
                                    property bool moved: false

                                    onPressed: function(mouse) {
                                        tile.forceActiveFocus(Qt.MouseFocusReason)
                                        win.selectedName = tile.modelData
                                        startPoint = mapToItem(diagram, mouse.x, mouse.y)
                                        moved = false
                                        if (tile.movable)
                                            diagram.beginDrag(tile.modelData)
                                    }

                                    onPositionChanged: function(mouse) {
                                        if (!pressed || diagram.dragging !== tile.modelData || !tile.movable)
                                            return
                                        const point = mapToItem(diagram, mouse.x, mouse.y)
                                        const dx = point.x - startPoint.x
                                        const dy = point.y - startPoint.y
                                        if (!moved && Math.abs(dx) + Math.abs(dy) < 4)
                                            return
                                        moved = true
                                        const threshold = Math.min(120, Math.round(7 / diagram.dragScale))
                                        const candidate = backend.snapPosition(tile.modelData,
                                            Math.round(tile.monitor.x + dx / diagram.dragScale),
                                            Math.round(tile.monitor.y + dy / diagram.dragScale),
                                            threshold)
                                        tile.deltaX = candidate.x - tile.monitor.x
                                        tile.deltaY = candidate.y - tile.monitor.y
                                    }

                                    onReleased: {
                                        const commit = moved && tile.movable
                                            && diagram.dragging === tile.modelData
                                        const finalX = tile.monitor.x + tile.deltaX
                                        const finalY = tile.monitor.y + tile.deltaY
                                        resetDrag()
                                        if (commit)
                                            backend.moveMonitor(tile.modelData, finalX, finalY, 0)
                                    }

                                    onCanceled: resetDrag()

                                    function resetDrag() {
                                        if (diagram.dragging === tile.modelData)
                                            diagram.dragging = ""
                                        tile.deltaX = 0
                                        tile.deltaY = 0
                                    }
                                }
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Bildschirme zum Anordnen ziehen.")
                        color: win.muted
                        elide: Text.ElideRight
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 295
                Layout.minimumWidth: 265
                Layout.fillHeight: true
                color: win.surface
                radius: theme.radius
                border.color: win.outline

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 14
                    spacing: 9

                    Label {
                        text: qsTr("Monitore")
                        color: win.foreground
                        font.pixelSize: 17
                        font.weight: Font.DemiBold
                    }

                    ListView {
                        id: monitorList

                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        clip: true
                        spacing: 4
                        boundsBehavior: Flickable.StopAtBounds
                        model: win.monitorItems
                        ScrollBar.vertical: ScrollBar {
                            id: monitorScroll
                            policy: monitorList.contentHeight > monitorList.height
                                    ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                        }

                        delegate: ItemDelegate {
                            id: monitorRow

                            required property var modelData

                            width: monitorList.width - (monitorScroll.visible ? monitorScroll.width : 0)
                            height: 48
                            highlighted: win.selectedMonitor !== null && win.selectedMonitor.name === modelData.name
                            Accessible.name: qsTr("Monitor %1, %2").arg(modelData.number)
                                .arg(modelData.model || modelData.connector || modelData.name)
                            Accessible.description: detail.text
                            onClicked: win.selectedName = modelData.name

                            contentItem: RowLayout {
                                spacing: 9

                                Rectangle {
                                    implicitWidth: 28
                                    implicitHeight: 28
                                    radius: Math.min(theme.radius, 14)
                                    color: monitorRow.highlighted ? theme.accent : "#303944"

                                    Label {
                                        anchors.centerIn: parent
                                        text: monitorRow.modelData.number
                                        color: monitorRow.highlighted ? theme.accentForeground : win.foreground
                                        font.weight: Font.DemiBold
                                    }
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1

                                    Label {
                                        Layout.fillWidth: true
                                        text: monitorRow.modelData.model || monitorRow.modelData.connector || monitorRow.modelData.name
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        color: win.foreground
                                        font.weight: Font.DemiBold
                                    }

                                    Label {
                                        id: detail
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        color: win.muted
                                        font.pixelSize: 12
                                        textFormat: Text.PlainText
                                        text: {
                                            const monitor = monitorRow.modelData
                                            const port = monitor.connector || monitor.name
                                            if (win.editing && monitor.connected === false)
                                                return qsTr("%1 · Nicht verbunden").arg(port)
                                            if (monitor.disabled)
                                                return qsTr("%1 · deaktiviert").arg(port)
                                            if (monitor.mirrored)
                                                return qsTr("%1 · gespiegelt").arg(port)
                                            return port
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 1
                        color: win.outline
                        visible: win.selectedMonitor !== null
                    }

                    ColumnLayout {
                        id: monitorDetails

                        Layout.fillWidth: true
                        visible: win.selectedMonitor !== null
                        spacing: 4

                        readonly property bool editable: !!win.selectedMonitor && win.selectedMonitor.editable

                        Label {
                            Layout.fillWidth: true
                            color: win.muted
                            visible: !!win.selectedMonitor && !win.selectedMonitor.disabled
                            text: win.selectedMonitor
                                  ? qsTr("Position %1, %2").arg(win.selectedMonitor.x).arg(win.selectedMonitor.y)
                                  : ""
                        }

                        Label {
                            Layout.fillWidth: true
                            color: win.muted
                            visible: !monitorDetails.editable
                            wrapMode: Text.Wrap
                            text: win.selectedMonitor && win.selectedMonitor.disabled
                                  ? qsTr("Deaktiviert") : qsTr("Nur Anzeige")
                        }

                        Label {
                            color: win.foreground
                            visible: monitorDetails.editable
                            text: qsTr("Auflösung")
                        }

                        ComboBox {
                            id: resolutionBox
                            objectName: "resolutionBox"

                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            visible: monitorDetails.editable
                            enabled: win.interactive
                            model: win.selectedMonitor ? win.selectedMonitor.resolutions : []
                            textRole: "text"
                            valueRole: "value"
                            Accessible.name: qsTr("Auflösung")
                            currentIndex: win.selectedMonitor
                                          ? win.valueIndex(model, win.selectedMonitor.resolution) : -1
                            onActivated: function(index) {
                                backend.setResolution(win.selectedMonitor.name, valueAt(index))
                            }
                        }

                        Label {
                            color: win.foreground
                            visible: monitorDetails.editable
                            text: qsTr("Bildwiederholrate")
                        }

                        ComboBox {
                            id: refreshBox
                            objectName: "refreshBox"

                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            visible: monitorDetails.editable
                            enabled: win.interactive
                            model: win.selectedMonitor ? win.selectedMonitor.refreshRates : []
                            textRole: "text"
                            valueRole: "value"
                            Accessible.name: qsTr("Bildwiederholrate")
                            currentIndex: win.selectedMonitor
                                          ? win.valueIndex(model, win.selectedMonitor.mode) : -1
                            onActivated: function(index) {
                                backend.setMode(win.selectedMonitor.name, valueAt(index))
                            }
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 9

            Label {
                Layout.fillWidth: true
                text: win.visibleStatus()
                textFormat: Text.PlainText
                color: backend.messageError && backend.phase === "idle" ? win.warning : win.muted
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }

            DesktopButton {
                text: qsTr("Neu laden")
                visible: !win.editing && !backend.available && win.ready
                onClicked: backend.refresh()
            }

            DesktopButton {
                text: qsTr("Verwerfen")
                flat: true
                enabled: win.interactive && backend.dirty
                onClicked: win.confirmDiscard(null)
            }

            DesktopButton {
                objectName: "activateEditedProfile"
                text: qsTr("Aktivieren")
                visible: win.editing
                enabled: win.ready && backend.available && !backend.dirty
                onClicked: {
                    const targetId = backend.editingProfile
                    if (backend.closeEditor())
                        backend.switchProfile(targetId)
                }
            }

            DesktopButton {
                objectName: "applyButton"
                text: win.editing ? qsTr("Profil speichern") : qsTr("Übernehmen")
                highlighted: true
                enabled: win.canApply
                onClicked: win.applyArrangement()
            }
        }
    }

    DesktopDialog {
        id: previewDialog

        objectName: "previewDialog"
        anchors.centerIn: Overlay.overlay
        width: Math.min(490, win.width - 34)
        modal: true
        visible: backend.phase === "preview"
        closePolicy: Popup.NoAutoClose
        title: qsTr("Anzeige beibehalten?")

        onOpened: Qt.callLater(function() {
            if (previewDialog.visible)
                revertButton.forceActiveFocus(Qt.TabFocusReason)
        })

        ColumnLayout {
            width: parent.width
            spacing: 11

            Label {
                Layout.fillWidth: true
                text: backend.targetProfileName
                    ? qsTr("Vorschau für „%1“. Prüfe, ob die Bildschirme ein Bild zeigen.").arg(backend.targetProfileName)
                    : qsTr("Prüfe, ob alle Bildschirme ein Bild zeigen.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                visible: backend.missingMonitors.length > 0
                text: qsTr("Nicht verbunden · %1").arg(backend.missingMonitors.join(", "))
                textFormat: Text.PlainText
                color: win.warning
                wrapMode: Text.Wrap
                maximumLineCount: 6
                elide: Text.ElideRight
            }

            Label {
                Layout.fillWidth: true
                visible: backend.ambiguousMonitors.length > 0
                text: qsTr("Nicht eindeutig zugeordnet · %1").arg(backend.ambiguousMonitors.join(", "))
                textFormat: Text.PlainText
                color: win.warning
                wrapMode: Text.Wrap
                maximumLineCount: 6
                elide: Text.ElideRight
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("Automatisches Zurücksetzen in %1 s").arg(backend.secondsRemaining)
                color: win.muted
            }

            ProgressBar {
                Layout.fillWidth: true
                from: 0
                to: 15
                value: backend.secondsRemaining
            }
        }

        footer: RowLayout {
            spacing: 8

            Item { Layout.fillWidth: true }

            DesktopButton {
                id: revertButton
                objectName: "revertButton"

                text: qsTr("Zurücksetzen")
                onClicked: backend.revert()
                Keys.onReturnPressed: backend.revert()
                Keys.onEnterPressed: backend.revert()
            }

            DesktopButton {
                id: keepButton
                objectName: "keepButton"

                text: qsTr("Beibehalten")
                highlighted: true
                onClicked: backend.confirm()
                Keys.onReturnPressed: backend.confirm()
                Keys.onEnterPressed: backend.confirm()
            }

            Item { Layout.preferredWidth: 12 }
        }
    }

    DesktopDialog {
        id: profileManager
        objectName: "profileManager"

        anchors.centerIn: Overlay.overlay
        width: Math.min(658, win.width - 34)
        modal: true
        title: qsTr("Profilverwaltung")

        property string selectedId: ""
        readonly property var selection: win.profileById(selectedId) || win.profiles[0] || null
        property bool actionFailed: false

        onAboutToShow: actionFailed = false

        ColumnLayout {
            width: parent.width
            spacing: 10

            Label {
                text: qsTr("Keine Profile")
                color: win.muted
                visible: !win.profiles.length
            }

            ListView {
                id: profileRows
                objectName: "profileRows"

                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(win.profiles.length * 55, Math.max(110, win.height - 310))
                visible: win.profiles.length > 0
                model: win.profiles
                clip: true
                spacing: 4
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { id: profileScroll }

                delegate: ItemDelegate {
                    id: profileRow
                    required property var modelData

                    objectName: "profileRow-" + modelData.id
                    width: profileRows.width - (profileScroll.visible ? profileScroll.width : 0)
                    height: 51
                    highlighted: profileManager.selection && profileManager.selection.id === modelData.id
                    enabled: win.ready
                    Accessible.name: modelData.name
                    Accessible.description: modelData.active ? qsTr("Aktives Profil") : ""
                    onClicked: {
                        profileManager.selectedId = modelData.id
                        profileManager.actionFailed = false
                    }

                    contentItem: RowLayout {
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1

                            Label {
                                Layout.fillWidth: true
                                text: profileRow.modelData.name
                                textFormat: Text.PlainText
                                color: win.foreground
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }

                            Label {
                                Layout.fillWidth: true
                                text: {
                                    const count = profileRow.modelData.monitorCount
                                    const disabled = profileRow.modelData.disabledCount
                                    const monitors = count === 1 ? qsTr("1 Monitor") : qsTr("%1 Monitore").arg(count)
                                    return disabled > 0 ? qsTr("%1 · %2 deaktiviert").arg(monitors).arg(disabled) : monitors
                                }
                                elide: Text.ElideRight
                                color: win.muted
                                font.pixelSize: 12
                            }
                        }

                        Label {
                            leftPadding: 8
                            rightPadding: 8
                            topPadding: 4
                            bottomPadding: 4
                            visible: profileRow.modelData.active
                            text: qsTr("Aktiv")
                            color: win.foreground
                            background: Rectangle {
                                color: Qt.alpha(theme.accent, 0.18)
                                radius: theme.radius
                            }
                        }
                    }
                }
            }

            RowLayout {
                visible: win.profiles.length > 0
                enabled: win.ready && !!profileManager.selection

                DesktopButton {
                    objectName: "editProfileAction"
                    text: qsTr("Bearbeiten")
                    onClicked: win.openEditor(profileManager.selection.id)
                }

                DesktopButton {
                    objectName: "renameProfileAction"
                    text: qsTr("Umbenennen")
                    onClicked: {
                        const profile = profileManager.selection
                        nameDialog.present("rename", profile.id, profile.name)
                    }
                }

                DesktopButton {
                    objectName: "duplicateProfileAction"
                    text: qsTr("Duplizieren")
                    onClicked: {
                        const profile = profileManager.selection
                        nameDialog.present("duplicate", profile.id, qsTr("Kopie von %1").arg(profile.name))
                    }
                }

                DesktopButton {
                    objectName: "deleteProfileAction"
                    text: qsTr("Löschen")
                    flat: true
                    destructive: true
                    onClicked: {
                        deleteDialog.profileId = profileManager.selection.id
                        deleteDialog.actionFailed = false
                        deleteDialog.open()
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: !win.ready || profileManager.actionFailed || backend.messageError
                text: win.visibleStatus()
                textFormat: Text.PlainText
                color: backend.messageError ? win.warning : win.muted
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
        }

        footer: RowLayout {
            spacing: 8

            Item { Layout.preferredWidth: 12 }

            DesktopButton {
                objectName: "createManagedProfile"
                text: qsTr("Profil anlegen")
                flat: true
                enabled: win.ready && backend.available && !backend.legacyAvailable
                onClicked: nameDialog.present("create", "", "")
            }

            DesktopButton {
                objectName: "openLegacyImport"
                text: qsTr("Alte Profile importieren")
                visible: backend.legacyAvailable
                enabled: win.ready
                onClicked: win.openLegacyImport()
            }

            Item { Layout.fillWidth: true }

            DesktopButton {
                text: qsTr("Schließen")
                onClicked: profileManager.close()
            }

            Item { Layout.preferredWidth: 12 }
        }
    }

    DesktopDialog {
        id: nameDialog
        objectName: "profileNameDialog"

        anchors.centerIn: Overlay.overlay
        width: Math.min(440, win.width - 34)
        modal: true
        title: operation === "rename" ? qsTr("Profil umbenennen")
               : operation === "duplicate" ? qsTr("Profil duplizieren") : qsTr("Neues Profil")

        property string operation: "create"
        property string profileId: ""
        property bool actionFailed: false

        function present(mode, id, suggestion) {
            operation = mode
            profileId = id
            actionFailed = false
            profileNameField.text = suggestion
            open()
        }

        function submit() {
            const name = profileNameField.text.trim()
            if (!name || !win.ready)
                return

            let saved = false
            if (operation === "create")
                saved = backend.createProfile(name)
            else if (operation === "rename")
                saved = backend.renameProfile(profileId, name)
            else
                saved = backend.duplicateProfile(profileId, name)

            if (saved) {
                const profile = win.profiles.find(candidate => candidate.name === name)
                if (profile)
                    profileManager.selectedId = profile.id
                close()
            } else {
                actionFailed = true
            }
        }

        onOpened: Qt.callLater(function() {
            if (nameDialog.visible) {
                profileNameField.forceActiveFocus(Qt.TabFocusReason)
                profileNameField.selectAll()
            }
        })

        ColumnLayout {
            width: parent.width
            spacing: 6

            Label {
                Layout.fillWidth: true
                visible: nameDialog.operation === "create"
                text: qsTr("Die aktuelle Monitoranordnung als Profil speichern.")
                wrapMode: Text.Wrap
            }

            Label {
                text: qsTr("Profilname")
            }

            TextField {
                id: profileNameField
                objectName: "profileNameField"

                Layout.fillWidth: true
                maximumLength: 80
                selectByMouse: true
                Accessible.name: qsTr("Profilname")
                onTextEdited: nameDialog.actionFailed = false
                onAccepted: nameDialog.submit()
            }

            Label {
                Layout.fillWidth: true
                visible: nameDialog.actionFailed
                text: backend.message
                textFormat: Text.PlainText
                color: win.warning
                wrapMode: Text.Wrap
            }
        }

        footer: RowLayout {
            spacing: 8

            Item { Layout.fillWidth: true }

            DesktopButton {
                text: qsTr("Abbrechen")
                flat: true
                onClicked: nameDialog.close()
            }

            DesktopButton {
                objectName: "saveProfileName"
                text: qsTr("Profil speichern")
                highlighted: true
                enabled: win.ready && profileNameField.text.trim().length > 0
                onClicked: nameDialog.submit()
            }

            Item { Layout.preferredWidth: 12 }
        }
    }

    DesktopDialog {
        id: deleteDialog
        objectName: "profileDeleteDialog"

        anchors.centerIn: Overlay.overlay
        width: Math.min(480, win.width - 34)
        modal: true
        title: qsTr("Profil löschen?")

        property string profileId: ""
        property bool actionFailed: false
        readonly property var selection: win.profileById(profileId)
        readonly property bool activeProfile: !!selection && selection.active

        function submit() {
            if (!selection || !win.ready)
                return
            const id = profileId
            const active = activeProfile
            const removeProfile = function() {
                if (backend.deleteProfile(id)) {
                    deleteDialog.close()
                    if (active)
                        profileManager.close()
                } else if (deleteDialog.visible) {
                    deleteDialog.actionFailed = true
                } else {
                    profileManager.actionFailed = true
                }
            }

            if (active && backend.dirty) {
                close()
                win.confirmDiscard(removeProfile)
            } else {
                removeProfile()
            }
        }

        ColumnLayout {
            width: parent.width
            spacing: 8

            Label {
                Layout.fillWidth: true
                text: !deleteDialog.selection ? "" : deleteDialog.activeProfile
                      ? qsTr("„%1“ ist aktiv. Teste zuerst die Standardanordnung. „Beibehalten“ löscht das Profil.")
                            .arg(deleteDialog.selection.name)
                      : qsTr("Die gespeicherte Anordnung „%1“ wird gelöscht.").arg(deleteDialog.selection.name)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                visible: deleteDialog.actionFailed
                text: backend.message
                textFormat: Text.PlainText
                color: win.warning
                wrapMode: Text.Wrap
            }
        }

        footer: RowLayout {
            spacing: 8

            Item { Layout.fillWidth: true }

            DesktopButton {
                text: qsTr("Abbrechen")
                flat: true
                onClicked: deleteDialog.close()
            }

            DesktopButton {
                objectName: "confirmProfileDelete"
                text: deleteDialog.activeProfile ? qsTr("Standard testen") : qsTr("Löschen")
                destructive: true
                enabled: win.ready && !!deleteDialog.selection
                onClicked: deleteDialog.submit()
            }

            Item { Layout.preferredWidth: 12 }
        }
    }

    DesktopDialog {
        id: importDialog
        objectName: "legacyImportDialog"

        anchors.centerIn: Overlay.overlay
        width: Math.min(590, win.width - 34)
        modal: true
        title: qsTr("Alte Profile importieren")

        onAboutToShow: backend.inspectLegacy()

        ScrollView {
            id: importSummary

            width: parent.width
            height: Math.min(240, importDetails.implicitHeight)
            contentWidth: availableWidth
            clip: true

            Label {
                id: importDetails
                objectName: "legacyImportDetails"

                width: importSummary.availableWidth
                text: backend.legacyImportSummary || qsTr("Bestehende Profile werden geprüft …")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
        }

        footer: RowLayout {
            spacing: 8

            Item { Layout.fillWidth: true }

            DesktopButton {
                text: qsTr("Abbrechen")
                flat: true
                onClicked: importDialog.close()
            }

            DesktopButton {
                objectName: "confirmLegacyImport"
                text: qsTr("Importieren")
                highlighted: true
                enabled: win.ready && backend.legacyImportReady
                onClicked: {
                    importDialog.close()
                    win.confirmDiscard(function() {
                        profileManager.actionFailed = !backend.importLegacy()
                    })
                }
            }

            Item { Layout.preferredWidth: 12 }
        }
    }

    DesktopDialog {
        id: discardDialog

        objectName: "discardDialog"
        anchors.centerIn: Overlay.overlay
        width: Math.min(390, win.width - 34)
        modal: true
        title: qsTr("Änderungen verwerfen?")
        standardButtons: Dialog.Cancel | Dialog.Discard

        Component.onCompleted: {
            standardButton(Dialog.Cancel).text = qsTr("Abbrechen")
            standardButton(Dialog.Discard).text = qsTr("Verwerfen")
        }

        onDiscarded: win.discardDraft()
        onRejected: win.afterDiscard = null
    }

    DesktopDialog {
        id: helpDialog

        anchors.centerIn: Overlay.overlay
        width: Math.min(495, win.width - 34)
        modal: true
        title: qsTr("Tastenkürzel")
        standardButtons: Dialog.Close

        Component.onCompleted: standardButton(Dialog.Close).text = qsTr("Schließen")

        GridLayout {
            width: parent.width
            columns: 2
            columnSpacing: 20
            rowSpacing: 6

            Repeater {
                model: [
                    qsTr("Pfeiltasten"), qsTr("Fokussierten Monitor um 1 Pixel verschieben"),
                    qsTr("Umschalt + Pfeiltasten"), qsTr("Fokussierten Monitor um 10 Pixel verschieben"),
                    qsTr("Leertaste"), qsTr("Anordnung übernehmen"),
                    qsTr("Strg + Z"), qsTr("Rückgängig"),
                    qsTr("Strg + Umschalt + Z"), qsTr("Wiederholen"),
                    "Esc", qsTr("Anzeige in der Vorschau zurücksetzen"),
                    "Q", qsTr("Fenster schließen"),
                    "?", qsTr("Tastenkürzel anzeigen")
                ]

                Label {
                    required property int index
                    required property string modelData

                    Layout.fillWidth: index % 2 !== 0
                    text: modelData
                    color: index % 2 === 0 ? win.foreground : win.muted
                    font.weight: index % 2 === 0 ? Font.DemiBold : Font.Normal
                    wrapMode: Text.Wrap
                }
            }
        }
    }
}

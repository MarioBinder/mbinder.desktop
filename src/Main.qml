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

        contentItem: Label {
            text: control.text
            font: control.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: control.enabled && control.highlighted ? theme.accentForeground
                   : (control.enabled ? win.foreground : win.muted)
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

    readonly property var monitorItems: backend.monitors
    readonly property var activeMonitors: monitorItems.filter(function(monitor) {
        return !monitor.disabled && !monitor.mirrored
            && monitor.logicalWidth > 0 && monitor.logicalHeight > 0
    })
    readonly property var selectedMonitor: monitorForSelection()
    readonly property bool interactive: backend.available && backend.phase === "idle"
    readonly property bool modalOpen: previewDialog.visible || discardDialog.visible || helpDialog.visible

    property string selectedName: ""
    property var canvasNames: []
    property string pendingProfile: ""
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

    function requestProfile(profile) {
        if (profile === backend.profile)
            return
        if (backend.dirty) {
            pendingProfile = profile
            discardDialog.open()
        } else {
            backend.switchProfile(profile)
        }
    }

    function discardDraft() {
        const profile = pendingProfile
        backend.discard()
        if (!profile) {
            allowClose = true
            close()
        } else if (profile !== backend.profile) {
            backend.switchProfile(profile)
        }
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
            pendingProfile = ""
            discardDialog.open()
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
        enabled: !previewDialog.visible && !discardDialog.visible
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
        enabled: win.interactive && backend.canApply && !win.modalOpen && win.canvasHasFocus()
        onActivated: backend.apply()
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
                text: win.title
                color: win.foreground
                font.pixelSize: 24
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            Label {
                text: qsTr("Profil")
                color: win.muted
            }

            Repeater {
                model: [
                    { label: qsTr("Home"), value: "home" },
                    { label: qsTr("Arbeit"), value: "arbeit" }
                ]

                DesktopButton {
                    required property var modelData

                    text: modelData.label
                    highlighted: backend.profile === modelData.value
                    enabled: win.interactive
                    Accessible.description: highlighted ? qsTr("Aktives Profil") : ""
                    onClicked: win.requestProfile(modelData.value)
                }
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
                            text: qsTr("Anordnung")
                            color: win.foreground
                            font.pixelSize: 17
                            font.weight: Font.DemiBold
                        }

                        DesktopButton {
                            objectName: "identifyButton"
                            text: qsTr("Monitore identifizieren")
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
                                border.width: selected || activeFocus ? 2 : 1
                                clip: true
                                ToolTip.visible: pointer.containsMouse && !pointer.pressed && !connector.visible
                                ToolTip.delay: 450
                                ToolTip.text: modelData

                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Monitor %1, %2").arg(monitor.number)
                                    .arg(monitor.model || modelData)
                                Accessible.description: modelData
                                Accessible.onPressAction: tile.forceActiveFocus()

                                onActiveFocusChanged: {
                                    if (activeFocus)
                                        win.selectedName = modelData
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
                                        text: tile.modelData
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
                                .arg(modelData.model || modelData.name)
                            Accessible.description: detail.text
                            onClicked: win.selectedName = modelData.name

                            contentItem: RowLayout {
                                spacing: 9

                                Rectangle {
                                    width: 28
                                    height: 28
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
                                        text: monitorRow.modelData.model || monitorRow.modelData.name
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
                                        text: {
                                            const monitor = monitorRow.modelData
                                            if (monitor.disabled)
                                                return qsTr("%1 · deaktiviert").arg(monitor.name)
                                            if (monitor.mirrored)
                                                return qsTr("%1 · gespiegelt").arg(monitor.name)
                                            return monitor.name
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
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
                color: backend.messageError && backend.phase === "idle" ? win.warning : win.muted
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }

            DesktopButton {
                text: qsTr("Neu laden")
                visible: !backend.available && backend.phase === "idle"
                onClicked: backend.refresh()
            }

            DesktopButton {
                text: qsTr("Verwerfen")
                flat: true
                enabled: win.interactive && backend.dirty
                onClicked: {
                    win.pendingProfile = backend.profile
                    discardDialog.open()
                }
            }

            DesktopButton {
                objectName: "applyButton"
                text: qsTr("Übernehmen")
                highlighted: true
                enabled: win.interactive && backend.canApply
                onClicked: backend.apply()
            }
        }
    }

    DesktopDialog {
        id: previewDialog

        objectName: "previewDialog"
        anchors.centerIn: Overlay.overlay
        width: Math.min(425, win.width - 34)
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
                text: qsTr("Prüfe, ob alle Bildschirme ein Bild zeigen.")
                wrapMode: Text.Wrap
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

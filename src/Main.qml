import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Dialogs as Files

ApplicationWindow {
    id: win
    width: 1080
    height: 740
    minimumWidth: 790
    minimumHeight: 610
    title: "Reqsend"
    visible: true
    color: theme.background
    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.foreground: theme.foreground
    Material.background: theme.background
    readonly property color ink: theme.foreground
    readonly property color subdued: Qt.tint(theme.background, Qt.alpha(ink, 0.62))
    readonly property color line: Qt.tint(theme.background, Qt.alpha(ink, 0.16))
    readonly property color panel: Qt.tint(theme.background, Qt.alpha(ink, 0.045))
    readonly property string mono: "monospace"
    property int selected: 0
    property var tabs: []
    property string activeTabId: ""
    property var paneOrder: []
    property var paneDrag: null
    property int splitMode: 1
    property bool workspaceReady: false
    property string tabToClose: ""
    readonly property int maxPanes: workspace.width >= 930 && workspace.height >= 740 ? 4 : 2
    readonly property int paneCount: Math.min(splitMode, maxPanes, tabs.length)
    readonly property bool sideBySide: workspace.width >= 840
    readonly property int dragSlotCount: dragSlotCountFor(paneDrag)
    readonly property var visibleTabs: paneCount <= 1 ? [activeTabId] : arrangePanes(paneCount)
    readonly property var currentTab: tab(activeTabId)
    readonly property string reqId: currentTab?.draft.id || ""
    readonly property string owner: currentTab?.owner || ""
    property string notice: backend.issue
    property var groups: backend.collections
    readonly property var collection: groups[selected] || null
    property string selectedFolder: ""
    property var collapsed: ({})
    readonly property var destinations: collectionRows(false)
    readonly property var treeRows: collectionRows(true)

    function collectionRows(visibleOnly) {
        const entries = [];
        function visit(node, rootIndex, depth, ancestors, path) {
            const fullPath = path ? path + " / " + node.name : node.name;
            entries.push({
                id: node.id,
                name: node.name,
                path: fullPath,
                rootIndex: rootIndex,
                depth: depth,
                ancestors: ancestors,
                count: node.requests.length
            });
            if (visibleOnly && collapsed[node.id])
                return;
            for (const folder of node.folders || [])
                visit(folder, rootIndex, depth + 1, ancestors.concat(node.id), fullPath);
            if (visibleOnly) {
                for (const request of node.requests)
                    entries.push({
                        request: request,
                        id: request.id,
                        parentId: node.id,
                        depth: depth + 1
                    });
            }
        }
        groups.forEach((group, index) => visit(group, index, 0, [], ""));
        return entries;
    }
    function selectDestination(entry, expand) {
        selected = entry.rootIndex;
        selectedFolder = entry.id;
        if (expand) {
            let state = Object.assign({}, collapsed);
            for (const id of entry.ancestors.concat(entry.id))
                delete state[id];
            collapsed = state;
        }
    }
    function toggleFolder(entry) {
        selectDestination(entry, false);
        let state = Object.assign({}, collapsed);
        state[entry.id] = !state[entry.id];
        collapsed = state;
    }
    function moveRequest(source, request, destination) {
        if (!backend.moveRequest(source, request, destination.id))
            return;
        for (const entry of tabs) {
            if (entry.draft.id === request)
                updateTab(entry.key, {
                    owner: destination.id
                });
        }
        selectDestination(destination, true);
        notice = qsTr("Request moved");
    }
    function tab(key) {
        return tabs.find(entry => entry.key === key) || null;
    }
    function tabTitle(entry) {
        return entry?.draft.name || entry?.draft.url || qsTr("Untitled request");
    }
    function arrangePanes(count) {
        const keys = paneOrder.concat(tabs.map(entry => entry.key));
        const visible = keys.filter((key, index) => keys.indexOf(key) === index && tab(key)).slice(0, count);
        if (!visible.includes(activeTabId))
            visible[visible.length - 1] = activeTabId;
        if (count === 3) {
            const gap = paneOrder.indexOf("");
            visible.splice(gap < 0 ? 3 : gap, 0, "");
        }
        return visible;
    }
    function requestTabKey(source) {
        if (!source)
            return "";
        return source.key || tabs.find(entry => entry.draft.id === source.requestId)?.key || "";
    }
    function setPanes(order, key) {
        paneOrder = order;
        splitMode = order.filter(Boolean).length;
        activeTabId = key;
        scheduleWorkspaceSave();
    }
    function addPane() {
        if (paneCount >= maxPanes)
            return;
        const order = visibleTabs.slice();
        const key = addTab({}, "", false);
        const gap = order.indexOf("");
        if (gap < 0)
            order.push(key);
        else
            order[gap] = key;
        setPanes(order, key);
        Qt.callLater(() => activePane()?.focusUrl(false));
    }
    function hidePane(key) {
        if (paneCount <= 1)
            return;
        const order = visibleTabs.filter(item => item && item !== key);
        setPanes(order, activeTabId === key ? order[0] : activeTabId);
    }
    function dropPane(source, slot) {
        const order = visibleTabs.slice();
        const slotCount = dragSlotCountFor(source);
        let key = requestTabKey(source);
        if (!key && source.request)
            key = addTab(source.request, source.from, false);
        if (!key || !tab(key))
            return;
        while (order.length < slotCount)
            order.push("");
        const previous = order.indexOf(key);
        if (previous >= 0) {
            order[previous] = order[slot];
        } else if (order[slot]) {
            // Keep the existing pane in the same column when adding a second row.
            const otherRow = slot ^ 2;
            const gap = otherRow < order.length && !order[otherRow] ? otherRow : order.indexOf("");
            if (gap >= 0)
                order[gap] = order[slot];
        }
        order[slot] = key;
        setPanes(order, key);
    }
    function dragSlotCountFor(source) {
        const key = requestTabKey(source);
        const count = Math.min(maxPanes, paneCount + (visibleTabs.includes(key) ? 0 : 1));
        return count >= 3 ? 4 : count;
    }
    function updateTab(key, changes, persist = true) {
        if (!tab(key))
            return;
        tabs = tabs.map(entry => entry.key === key ? Object.assign({}, entry, changes) : entry);
        if (persist)
            scheduleWorkspaceSave();
    }
    function activateTab(key) {
        if (key === activeTabId || !tab(key))
            return;
        if (!visibleTabs.includes(key)) {
            const order = arrangePanes(Math.min(splitMode, tabs.length));
            order[order.indexOf(activeTabId)] = key;
            paneOrder = order;
        }
        activeTabId = key;
        scheduleWorkspaceSave();
    }
    function addTab(draft, ownerId, reuseEmpty) {
        const entry = {
            key: backend.newId(),
            draft: draft,
            owner: ownerId,
            dirty: false,
            section: 0
        };
        if (reuseEmpty && currentTab && !currentTab.dirty && !reqId && !currentTab.draft.url) {
            updateTab(activeTabId, {
                draft: draft,
                owner: ownerId,
                dirty: false,
                section: 0,
                response: null
            });
            activePane()?.reload();
            return activeTabId;
        }
        const previous = activeTabId;
        const order = visibleTabs.filter(key => !!key);
        tabs = tabs.concat(entry);
        if (order.filter(Boolean).length < paneCount) {
            const gap = order.indexOf("");
            if (gap < 0)
                order.push(entry.key);
            else
                order[gap] = entry.key;
        } else if (order.includes(previous))
            order[order.indexOf(previous)] = entry.key;
        paneOrder = order;
        activeTabId = entry.key;
        scheduleWorkspaceSave();
        return entry.key;
    }
    function newRequest() {
        addTab({}, "", false);
        Qt.callLater(() => activePane()?.focusUrl(false));
    }
    function openRequest(request, ownerId) {
        const existing = tabs.find(entry => entry.draft.id === request.id);
        if (existing)
            activateTab(existing.key);
        else
            addTab(request, ownerId, true);
    }
    function openCreateRequest(entry) {
        createRequest.target = entry;
        createName.clear();
        createForm.load({});
        createRequest.error = "";
        createRequest.open();
    }
    function closeTab(key) {
        if (tab(key)?.dirty) {
            tabToClose = key;
            discard.open();
        } else {
            removeTab(key);
        }
    }
    function removeTab(key) {
        const index = tabs.findIndex(entry => entry.key === key);
        if (index < 0)
            return;
        const next = tabs.filter(entry => entry.key !== key);
        paneOrder = paneOrder.filter(item => item !== key);
        if (key === activeTabId)
            activeTabId = next[Math.min(index, next.length - 1)]?.key || "";
        tabs = next;
        backend.cancel(key);
        if (!tabs.length)
            addTab({}, "", false);
        scheduleWorkspaceSave();
    }
    function activePane() {
        const index = visibleTabs.indexOf(activeTabId);
        return index >= 0 ? panes.itemAt(index) : null;
    }
    function save(key = activeTabId) {
        const entry = tab(key);
        if (!entry)
            return;
        activateTab(key);
        if (entry.draft.id) {
            if (backend.saveRequest(entry.owner, entry.draft)) {
                updateTab(key, {
                    dirty: false
                });
                notice = qsTr("Request saved");
            }
        } else {
            saveDialog.tabKey = key;
            saveName.text = entry.draft.name || entry.draft.url || "";
            const id = selectedFolder || collection?.id;
            destination.currentIndex = destinations.findIndex(item => item.id === id);
            saveDialog.open();
        }
    }
    function renameRequest(key, name) {
        const entry = tab(key);
        name = name.trim();
        if (!entry || !name)
            return false;
        if (name === entry.draft.name)
            return true;
        if (entry.draft.id && !backend.renameRequest(entry.owner, entry.draft.id, name))
            return false;
        updateTab(key, {
            draft: Object.assign({}, entry.draft, {
                name: name
            }),
            dirty: entry.dirty || !entry.draft.id
        });
        return true;
    }
    function isWebSocket(url) {
        return /^wss?:/i.test((url || "").trim());
    }
    function connectSocket(key) {
        const entry = tab(key);
        if (!entry || backend.activeRequests.includes(key))
            return;
        notice = "";
        activateTab(key);
        activePane()?.showResult();
        if (!backend.connectWebSocket(entry.draft, key))
            updateTab(key, {
                socketError: backend.issue
            }, false);
    }
    function sendRequest(key = activeTabId) {
        const entry = tab(key);
        if (!entry || backend.activeRequests.includes(key))
            return;
        if (isWebSocket(entry.draft.url)) {
            if (entry.socketState === "connected")
                activePane()?.sendSocketMessage();
            else if (!entry.socketState || entry.socketState === "disconnected")
                connectSocket(key);
            return;
        }
        notice = "";
        activateTab(key);
        activePane()?.showResult();
        updateTab(key, {
            response: null
        }, false);
        if (!backend.send(entry.draft, key))
            updateTab(key, {
                response: {
                    error: backend.issue,
                    headers: ""
                }
            }, false);
    }
    function scheduleWorkspaceSave() {
        if (workspaceReady)
            workspaceSave.restart();
    }
    function saveWorkspace(flush) {
        const drafts = tabs.map(entry => ({
                    key: entry.key,
                    draft: entry.draft,
                    owner: entry.owner,
                    dirty: entry.dirty,
                    section: entry.section
                }));
        backend.saveWorkspace({
            tabs: drafts,
            active: activeTabId,
            layout: splitMode,
            panes: paneOrder
        }, flush);
    }
    Component.onCompleted: {
        const session = backend.loadWorkspace();
        tabs = (session.tabs || []).filter(entry => entry.key && entry.draft);
        if (tabs.length) {
            activeTabId = tab(session.active) ? session.active : tabs[0].key;
            paneOrder = session.panes || [];
            splitMode = [1, 2, 3, 4].includes(session.layout) ? session.layout : 1;
        } else {
            addTab({}, "", false);
        }
        workspaceReady = true;
    }
    onClosing: {
        workspaceSave.stop();
        saveWorkspace(true);
    }
    Timer {
        id: workspaceSave
        interval: 300
        onTriggered: win.saveWorkspace(false)
    }
    Connections {
        target: backend
        function onIssueChanged() {
            win.notice = backend.issue;
        }
        function onWebSocketState(tabId, state, error) {
            win.updateTab(tabId, {
                socketState: state,
                socketError: error
            }, false);
        }
        function onWebSocketMessage(tabId, kind, value) {
            const entry = win.tab(tabId);
            if (entry)
                win.updateTab(tabId, {
                    socketLog: (entry.socketLog || []).slice(-99).concat({
                        kind: kind,
                        text: value
                    })
                }, false);
        }
        function onReceived(value) {
            win.updateTab(value.tabId, {
                response: value
            }, false);
        }
    }
    Shortcut {
        sequence: "Ctrl+Return"
        enabled: !win.modalOpen
        onActivated: win.sendRequest()
    }
    Shortcut {
        sequence: "Ctrl+S"
        enabled: !win.modalOpen
        onActivated: win.save()
    }
    Shortcut {
        sequences: ["Ctrl+T", "Ctrl+N"]
        enabled: !win.modalOpen
        onActivated: win.newRequest()
    }
    Shortcut {
        sequence: "Ctrl+W"
        enabled: !win.modalOpen
        onActivated: win.closeTab(win.activeTabId)
    }
    Shortcut {
        sequence: "Ctrl+L"
        enabled: !win.modalOpen
        onActivated: win.activePane()?.focusUrl(true)
    }
    readonly property bool modalOpen: saveDialog.visible || newGroup.visible || newFolder.visible || createRequest.visible || discard.visible || win.activePane()?.pickingFile === true || exportPicker.visible || importPicker.visible

    component Caption: Label {
        color: win.ink
        font.pixelSize: 14
        textFormat: Text.PlainText
    }
    component Eyebrow: Caption {
        font.pixelSize: 11
        font.letterSpacing: 1.4
        font.weight: Font.DemiBold
        color: win.subdued
    }
    component Rule: Rectangle {
        color: win.line
        Layout.fillWidth: true
        implicitHeight: 1
    }
    component Btn: Button {
        id: b
        property bool primary: false
        property bool quiet: false
        topInset: 0
        bottomInset: 0
        implicitHeight: 36
        implicitWidth: Math.max(36, implicitContentWidth + 26)
        padding: 8
        leftPadding: 13
        rightPadding: 13
        contentItem: Caption {
            text: b.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: b.primary ? theme.accentForeground : win.ink
            font.weight: Font.Medium
        }
        background: Rectangle {
            radius: 5
            border.color: b.activeFocus ? theme.accent : b.quiet || b.primary ? "transparent" : win.line
            color: b.primary ? theme.accent : b.hovered || b.down ? win.line : b.quiet ? "transparent" : win.panel
        }
        opacity: enabled ? 1 : 0.45
    }
    component Appear: Transition {
        NumberAnimation {
            property: "opacity"
            from: 0
            to: 1
            duration: 75
            easing.type: Easing.OutQuad
        }
    }
    component Disappear: Transition {
        NumberAnimation {
            property: "opacity"
            from: 1
            to: 0
            duration: 50
        }
    }
    component Choice: ComboBox {
        popup.enter: Appear {}
        popup.exit: Disappear {}
    }
    component Entry: TextField {
        id: field
        required property string hint
        Accessible.name: hint
        property real lift: activeFocus || length > 0 || preeditText.length > 0 ? 1 : 0
        Behavior on lift {
            NumberAnimation {
                duration: 65
                easing.type: Easing.OutQuad
            }
        }
        selectByMouse: true
        leftPadding: 12
        rightPadding: 10
        font.pixelSize: 14
        implicitHeight: 40
        color: win.ink
        Item {
            id: floatingHint
            width: fieldLabel.width + 6
            height: fieldLabel.height
            x: field.effectiveHorizontalAlignment === TextInput.AlignRight ? field.width - field.rightPadding - width + 3 : field.leftPadding - 3
            y: (field.height * (1 - field.lift) - height) / 2
            z: 1

            Rectangle {
                anchors.fill: parent
                // Cover the outline where the label crosses it, including antialiased edges.
                visible: floatingHint.y <= 2 && fieldLabel.width > 0
                color: fieldOutline.color
            }
            Text {
                id: fieldLabel
                x: 3
                text: field.hint
                textFormat: Text.PlainText
                font.family: field.font.family
                font.pixelSize: Math.round(field.font.pixelSize - 2 * field.lift)
                color: field.activeFocus ? theme.accent : win.subdued
                width: Math.min(implicitWidth, Math.max(0, field.width - field.leftPadding - field.rightPadding))
                elide: Text.ElideRight
                Accessible.ignored: true
            }
        }
        background: Rectangle {
            id: fieldOutline
            radius: 5
            color: theme.background
            border.color: field.activeFocus ? theme.accent : field.hovered ? win.subdued : win.line
        }
    }
    component Tab: Btn {
        id: t
        property bool chosen: false
        quiet: true
        contentItem: Caption {
            text: t.text
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: t.chosen ? win.ink : win.subdued
            font.weight: t.chosen ? Font.DemiBold : Font.Normal
        }
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 2
            color: theme.accent
            visible: t.chosen
        }
    }
    RowLayout {
        anchors.fill: parent
        spacing: 0
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true
        Rectangle {
            Layout.preferredWidth: win.width < 950 ? 205 : 244
            Layout.fillHeight: true
            color: win.panel
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 12
                RowLayout {
                    Layout.topMargin: 8
                    spacing: 10
                    Rectangle {
                        implicitWidth: 31
                        implicitHeight: 31
                        radius: 7
                        color: theme.accent
                        Label {
                            anchors.centerIn: parent
                            text: "›_"
                            font.family: win.mono
                            font.bold: true
                            font.pixelSize: 19
                            color: theme.accentForeground
                        }
                    }
                    Caption {
                        text: "Reqsend"
                        font.pixelSize: 23
                        font.weight: Font.DemiBold
                    }
                }
                Btn {
                    text: qsTr("+  New request")
                    Layout.fillWidth: true
                    Layout.topMargin: 16
                    onClicked: win.newRequest()
                }
                RowLayout {
                    Layout.topMargin: 12
                    Layout.fillWidth: true
                    Eyebrow {
                        text: qsTr("COLLECTIONS")
                        Layout.fillWidth: true
                    }
                    Btn {
                        text: "+"
                        quiet: true
                        Accessible.name: qsTr("New collection")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("New collection")
                        onClicked: newGroup.start(null)
                    }
                }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: availableWidth
                    Column {
                        width: parent.width
                        spacing: 4
                        Repeater {
                            model: win.treeRows
                            delegate: ItemDelegate {
                                id: treeItem
                                required property var modelData
                                readonly property bool isFolder: !modelData.request
                                readonly property bool selected: isFolder ? (win.selectedFolder || win.collection?.id) === modelData.id : win.reqId === modelData.id
                                objectName: isFolder ? "collection-" + modelData.id : "request-" + modelData.id
                                width: parent.width
                                height: isFolder ? 38 : 34
                                leftPadding: 8 + Math.min(modelData.depth, 6) * 12
                                rightPadding: 8
                                function openSavedRequest() {
                                    const entry = modelData;
                                    win.selectDestination(win.destinations.find(node => node.id === entry.parentId), false);
                                    win.openRequest(entry.request, entry.parentId);
                                }
                                onClicked: {
                                    if (isFolder)
                                        win.toggleFolder(modelData);
                                    else
                                        openSavedRequest();
                                }
                                DropArea {
                                    id: requestDrop
                                    anchors.fill: parent
                                    enabled: treeItem.isFolder
                                    keys: ["reqsend-request"]
                                    onEntered: drag => {
                                        drag.accepted = !!drag.source?.payload?.requestId && drag.source.payload.from !== treeItem.modelData.id;
                                    }
                                    onDropped: drop => {
                                        const source = drop.source?.payload;
                                        const destination = treeItem.modelData;
                                        if (source?.requestId && source.from !== destination.id) {
                                            drop.acceptProposedAction();
                                            Qt.callLater(win.moveRequest, source.from, source.requestId, destination);
                                        }
                                    }
                                }
                                RequestDrag {
                                    id: requestDrag
                                    onTapped: treeItem.openSavedRequest()
                                    payload: treeItem.isFolder ? null : {
                                        request: treeItem.modelData.request,
                                        requestId: treeItem.modelData.id,
                                        from: treeItem.modelData.parentId
                                    }
                                }
                                TapHandler {
                                    enabled: treeItem.isFolder
                                    acceptedButtons: Qt.RightButton
                                    onTapped: point => groupMenu.show(treeItem, point.position)
                                }
                                Keys.onPressed: event => {
                                    if (isFolder && event.key === Qt.Key_Menu) {
                                        groupMenu.show(treeItem, Qt.point(width / 2, height / 2));
                                        event.accepted = true;
                                    }
                                }
                                contentItem: RowLayout {
                                    opacity: requestDrag.dragging ? 0.45 : 1
                                    Caption {
                                        text: treeItem.isFolder ? (win.collapsed[treeItem.modelData.id] ? "▸" : "▾") : treeItem.modelData.request.method
                                        color: treeItem.isFolder ? win.subdued : theme.accent
                                        font.family: win.mono
                                        font.pixelSize: treeItem.isFolder ? 14 : 10
                                        Layout.maximumWidth: 54
                                        elide: Text.ElideRight
                                    }
                                    Caption {
                                        text: treeItem.isFolder ? treeItem.modelData.name : treeItem.modelData.request.name
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        font.weight: treeItem.isFolder || win.tabs.some(entry => entry.draft.id === treeItem.modelData.id) ? Font.DemiBold : Font.Normal
                                    }
                                    Caption {
                                        visible: treeItem.isFolder
                                        text: treeItem.isFolder ? treeItem.modelData.count : ""
                                        color: win.subdued
                                        font.family: win.mono
                                        font.pixelSize: 11
                                    }
                                }
                                background: Rectangle {
                                    radius: 5
                                    border.color: requestDrop.containsDrag ? theme.accent : "transparent"
                                    color: requestDrop.containsDrag ? Qt.tint(win.panel, Qt.alpha(theme.accent, 0.18)) : treeItem.hovered || treeItem.activeFocus ? win.line : treeItem.selected ? Qt.tint(win.panel, Qt.alpha(theme.accent, 0.10)) : "transparent"
                                }
                            }
                        }
                    }
                }
                Rule {}
                Btn {
                    text: qsTr("Import collection…")
                    Layout.fillWidth: true
                    onClicked: importPicker.open()
                }
                Btn {
                    text: qsTr("Export collection…")
                    Layout.fillWidth: true
                    enabled: !!win.collection
                    onClicked: exportPicker.open()
                }
            }
        }
        Rectangle {
            Layout.fillHeight: true
            implicitWidth: 1
            color: win.line
        }
        ColumnLayout {
            id: workspace
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 12
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                ScrollView {
                    id: tabStrip
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    contentHeight: availableHeight
                    clip: true
                    ScrollBar.vertical.policy: ScrollBar.AlwaysOff
                    Row {
                        id: tabRow
                        spacing: 4
                        Repeater {
                            id: tabButtons
                            model: win.tabs.length
                            delegate: Row {
                                required property int index
                                objectName: "workspaceTab-" + index
                                readonly property var entry: win.tabs[index]
                                Tab {
                                    id: requestTab
                                    objectName: "selectTab-" + parent.index
                                    text: win.tabTitle(parent.entry) + (parent.entry.dirty ? " •" : "")
                                    chosen: parent.entry.key === win.activeTabId
                                    width: Math.min(175, implicitWidth)
                                    onClicked: win.activateTab(parent.entry.key)
                                    RequestDrag {
                                        onTapped: win.activateTab(requestTab.parent.entry.key)
                                        payload: {
                                            return {
                                                key: requestTab.parent.entry.key
                                            };
                                        }
                                    }
                                }
                                Btn {
                                    quiet: true
                                    text: "×"
                                    Accessible.name: qsTr("Close tab")
                                    onClicked: win.closeTab(parent.entry.key)
                                }
                            }
                        }
                    }
                }
                Item {
                    Layout.preferredWidth: addPaneButton.implicitWidth
                    Layout.preferredHeight: addPaneButton.implicitHeight
                    HoverHandler {
                        id: paneButtonHover
                    }
                    Btn {
                        id: addPaneButton
                        objectName: "addPane"
                        anchors.fill: parent
                        text: "+"
                        enabled: win.paneCount < win.maxPanes
                        Accessible.name: qsTr("Add pane")
                        ToolTip.visible: paneButtonHover.hovered
                        ToolTip.text: enabled ? qsTr("Add pane") : qsTr("Pane limit reached")
                        onClicked: win.addPane()
                    }
                }
            }
            Connections {
                target: win
                function onActiveTabIdChanged() {
                    Qt.callLater(workspace.revealActiveTab);
                }
            }
            function revealActiveTab() {
                const tabItem = tabButtons.itemAt(win.tabs.findIndex(entry => entry.key === win.activeTabId));
                const strip = tabStrip.contentItem;
                if (!tabItem)
                    return;
                if (tabItem.x < strip.contentX)
                    strip.contentX = tabItem.x;
                else if (tabItem.x + tabItem.width > strip.contentX + tabStrip.availableWidth)
                    strip.contentX = tabItem.x + tabItem.width - tabStrip.availableWidth;
            }
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                GridLayout {
                    anchors.fill: parent
                    columns: win.paneCount > 1 && win.sideBySide ? 2 : 1
                    uniformCellWidths: true
                    uniformCellHeights: true
                    rowSpacing: 8
                    columnSpacing: 8
                    Repeater {
                        id: panes
                        model: 4
                        delegate: RequestPane {
                            required property int index
                            tabId: win.visibleTabs[index] || ""
                            compact: win.paneCount > 1
                            visible: index < win.visibleTabs.length
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumWidth: 0
                            Layout.minimumHeight: 0
                        }
                    }
                }
                Repeater {
                    model: 4
                    delegate: DropArea {
                        id: paneDrop
                        required property int index
                        readonly property int columns: win.dragSlotCount > 1 && win.sideBySide ? 2 : 1
                        readonly property int rows: Math.ceil(win.dragSlotCount / columns)
                        objectName: "paneDrop-" + index
                        enabled: visible
                        visible: !!win.paneDrag && index < win.dragSlotCount
                        keys: ["reqsend-pane"]
                        width: parent.width / columns
                        height: parent.height / rows
                        x: (index % columns) * width
                        y: Math.floor(index / columns) * height
                        z: 2
                        onDropped: drop => {
                            const source = drop.source?.payload;
                            if (source) {
                                drop.acceptProposedAction();
                                Qt.callLater(win.dropPane, source, index);
                            }
                        }
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: 4
                            visible: paneDrop.containsDrag
                            radius: 8
                            border.width: 2
                            border.color: theme.accent
                            color: Qt.alpha(theme.accent, 0.2)
                            Caption {
                                anchors.centerIn: parent
                                padding: 8
                                text: qsTr("Drop request here")
                                background: Rectangle {
                                    radius: 5
                                    color: theme.background
                                }
                            }
                        }
                    }
                }
            }
            Caption {
                visible: !!win.notice
                text: win.notice
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: win.subdued
            }
        }
    }

    component RequestDrag: Item {
        id: dragHandle
        required property var payload
        signal tapped
        readonly property bool dragging: handler.active
        anchors.fill: parent

        Item {
            id: carrier
            readonly property var payload: dragHandle.payload
            property var releasePosition: null
            x: releasePosition ? releasePosition.x : handler.centroid.position.x
            y: releasePosition ? releasePosition.y : handler.centroid.position.y
            Drag.keys: payload?.requestId ? ["reqsend-request", "reqsend-pane"] : ["reqsend-pane"]
            Drag.supportedActions: Qt.MoveAction
            Drag.proposedAction: Qt.MoveAction
        }
        TapHandler {
            enabled: !!dragHandle.payload
            acceptedButtons: Qt.LeftButton
            gesturePolicy: TapHandler.DragThreshold
            onTapped: dragHandle.tapped()
        }
        DragHandler {
            id: handler
            enabled: !!dragHandle.payload
            acceptedButtons: Qt.LeftButton
            target: null
            cursorShape: Qt.ClosedHandCursor
            onGrabChanged: (transition, point) => {
                if (transition === PointerDevice.GrabExclusive) {
                    carrier.releasePosition = null;
                    win.paneDrag = dragHandle.payload;
                    carrier.Drag.start(Qt.MoveAction);
                } else if (transition === PointerDevice.UngrabExclusive) {
                    carrier.releasePosition = dragHandle.mapFromItem(null, point.scenePosition);
                    carrier.Drag.drop();
                    win.paneDrag = null;
                } else if (transition === PointerDevice.CancelGrabExclusive) {
                    carrier.Drag.cancel();
                    win.paneDrag = null;
                }
            }
        }
    }

    component RequestPane: Rectangle {
        id: pane
        required property string tabId
        property bool compact: false
        property bool ready: false
        property bool renaming: false
        property int responseTab: 0
        property bool showResponse: false
        readonly property bool switchView: compact && height < 360
        readonly property bool responseVisible: !switchView || showResponse
        readonly property var entry: win.tab(tabId)
        readonly property bool socketMode: win.isWebSocket(entry?.draft.url)
        readonly property string socketState: entry?.socketState || "disconnected"
        readonly property bool socketBusy: socketState !== "disconnected"
        readonly property var result: entry?.response || null
        readonly property bool sending: backend.activeRequests.includes(tabId)
        readonly property bool pickingFile: requestForm.pickingFile
        color: theme.background
        radius: 6
        border.color: tabId === win.activeTabId && compact ? theme.accent : win.line
        border.width: tabId && compact ? 1 : 0
        clip: true

        function reload() {
            renaming = false;
            const current = win.tab(tabId);
            requestForm.load(current?.draft || {}, current?.section || 0);
            responseTab = 0;
            showResponse = false;
        }
        function finishRename() {
            renaming = false;
            requestTitle.forceActiveFocus();
        }
        function focusUrl(select) {
            showResponse = false;
            requestForm.focusUrl(select);
        }
        function sendSocketMessage() {
            if (socketState !== "connected" || !entry?.socketInput)
                return;
            if (backend.sendWebSocket(tabId, entry.socketInput, !!entry.socketBinary))
                win.updateTab(tabId, {
                    socketInput: ""
                }, false);
        }
        function showResult() {
            if (switchView)
                showResponse = true;
            responseTab = 0;
        }
        onTabIdChanged: if (ready)
            reload()
        Component.onCompleted: {
            ready = true;
            reload();
        }
        TapHandler {
            onTapped: win.activateTab(pane.tabId)
        }
        ColumnLayout {
            visible: !!pane.tabId
            anchors.fill: parent
            anchors.margins: pane.compact ? 8 : 10
            spacing: pane.compact ? 4 : 10
            RowLayout {
                Layout.fillWidth: true
                Btn {
                    id: requestTitle
                    objectName: "requestTitle"
                    visible: !pane.renaming
                    quiet: true
                    text: win.tabTitle(pane.entry)
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    leftPadding: 0
                    Accessible.description: qsTr("Rename request")
                    ToolTip.visible: visible && hovered
                    ToolTip.text: qsTr("Rename request")
                    contentItem: Caption {
                        text: requestTitle.text
                        verticalAlignment: Text.AlignVCenter
                        font.pixelSize: pane.compact ? 14 : 22
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    onClicked: {
                        win.activateTab(pane.tabId);
                        nameEditor.text = pane.entry.draft.name || "";
                        pane.renaming = true;
                        nameEditor.forceActiveFocus();
                        nameEditor.selectAll();
                    }
                }
                Entry {
                    id: nameEditor
                    objectName: "requestTitleEditor"
                    visible: pane.renaming
                    hint: qsTr("Request name")
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    implicitHeight: 36
                    onAccepted: if (win.renameRequest(pane.tabId, text))
                        pane.finishRename()
                    Keys.onEscapePressed: pane.finishRename()
                    onActiveFocusChanged: if (!activeFocus)
                        pane.renaming = false
                }
                Btn {
                    visible: pane.switchView
                    text: pane.showResponse ? qsTr("Request") : pane.socketMode ? qsTr("Messages") : qsTr("Response")
                    onClicked: pane.showResponse = !pane.showResponse
                }
                Btn {
                    visible: pane.switchView && pane.showResponse && (pane.sending || pane.socketBusy)
                    enabled: pane.socketState !== "closing"
                    text: pane.socketState === "connected" ? qsTr("Disconnect") : qsTr("Cancel")
                    onClicked: backend.cancel(pane.tabId)
                }
                Btn {
                    visible: pane.compact
                    quiet: true
                    text: "×"
                    Accessible.name: qsTr("Hide pane")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Hide pane")
                    onClicked: win.hidePane(pane.tabId)
                }
                Btn {
                    text: qsTr("Save")
                    onClicked: win.save(pane.tabId)
                }
            }
            RequestForm {
                id: requestForm
                viewKey: pane.tabId
                compact: pane.compact
                sending: pane.sending
                socketState: pane.socketState
                onCancelRequested: backend.cancel(pane.tabId)
                onActivated: win.activateTab(pane.tabId)
                canSend: true
                visible: !pane.switchView || !pane.showResponse
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: 260
                Layout.minimumHeight: pane.compact ? 150 : 232
                onEdited: if (pane.entry)
                    win.updateTab(pane.tabId, {
                        draft: Object.assign({}, pane.entry.draft, draft()),
                        dirty: true
                    })
                onSectionChanged: if (!loading && pane.entry)
                    win.updateTab(pane.tabId, {
                        section: section
                    })
                onSendRequested: win.sendRequest(pane.tabId)
                onConnectRequested: win.connectSocket(pane.tabId)
            }
            Rule {
                visible: !pane.switchView
            }
            RowLayout {
                visible: pane.responseVisible && !pane.socketMode
                Layout.topMargin: pane.compact ? 2 : 6
                Caption {
                    text: qsTr("Response")
                    font.pixelSize: pane.compact ? 14 : 20
                    font.weight: Font.DemiBold
                    Layout.fillWidth: true
                }
                Caption {
                    visible: !!pane.result
                    text: pane.result?.status ? pane.result.status + " " + pane.result.reason : ""
                    color: pane.result?.status >= 400 ? (theme.colors.red || win.ink) : (theme.colors.green || win.ink)
                    font.bold: true
                }
                Caption {
                    visible: !!pane.result
                    text: pane.result?.ms !== undefined ? pane.result.ms + " ms   ·   " + pane.result.bytes + " B" : ""
                    font.family: win.mono
                    color: win.subdued
                    font.pixelSize: 12
                }
            }
            RowLayout {
                visible: pane.responseVisible && !pane.socketMode && !!pane.result
                Tab {
                    text: qsTr("Body")
                    chosen: pane.responseTab === 0
                    onClicked: pane.responseTab = 0
                }
                Tab {
                    text: qsTr("Headers")
                    chosen: pane.responseTab === 1
                    onClicked: pane.responseTab = 1
                }
                Caption {
                    visible: !!pane.result?.truncated
                    text: qsTr("Preview truncated")
                    color: win.subdued
                }
            }
            Rectangle {
                visible: pane.responseVisible && !pane.socketMode
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: 175
                Layout.minimumHeight: pane.compact ? 36 : 70
                radius: 6
                color: win.panel
                border.color: win.line
                Column {
                    anchors.centerIn: parent
                    visible: !pane.result
                    spacing: 7
                    Caption {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: !pane.compact
                        text: "‹ ›"
                        font.family: win.mono
                        font.pixelSize: 23
                        color: win.subdued
                    }
                    Caption {
                        text: pane.sending ? qsTr("Waiting for response…") : pane.compact ? qsTr("No response") : qsTr("Send a request to see the response.")
                        color: win.subdued
                    }
                }
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: 7
                    visible: !!pane.result
                    clip: true
                    TextArea {
                        readOnly: true
                        selectByMouse: true
                        font.family: win.mono
                        font.pixelSize: 13
                        wrapMode: TextEdit.WrapAnywhere
                        textFormat: TextEdit.PlainText
                        text: !visible || !pane.result ? "" : pane.responseTab === 1 ? pane.result.headers : [pane.result.error, pane.result.body].filter(Boolean).join("\n\n") || qsTr("Empty response body")
                    }
                }
            }
            ColumnLayout {
                visible: pane.responseVisible && pane.socketMode
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: 230
                Layout.minimumHeight: 90
                spacing: 5
                RowLayout {
                    Layout.fillWidth: true
                    Caption {
                        text: qsTr("Messages")
                        font.weight: Font.DemiBold
                        Layout.fillWidth: true
                    }
                    Caption {
                        text: pane.socketState === "connected" ? qsTr("Connected") : pane.socketState === "connecting" ? qsTr("Connecting…") : pane.socketState === "closing" ? qsTr("Disconnecting…") : qsTr("Disconnected")
                        color: pane.socketState === "connected" ? (theme.colors.green || win.ink) : win.subdued
                    }
                }
                Caption {
                    visible: !!pane.entry?.socketError
                    text: pane.entry?.socketError || ""
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 34
                    color: win.panel
                    radius: 5
                    border.color: win.line
                    ListView {
                        id: socketLog
                        readonly property var entries: pane.entry?.socketLog || []
                        anchors.fill: parent
                        anchors.margins: 6
                        clip: true
                        spacing: 5
                        model: entries.length
                        onEntriesChanged: if (visible)
                            Qt.callLater(positionViewAtEnd)
                        delegate: Column {
                            required property int index
                            readonly property var entry: socketLog.entries[index]
                            width: socketLog.width
                            Caption {
                                text: parent.entry?.kind === "sent" ? qsTr("Sent") : parent.entry?.kind === "binary" ? qsTr("Received · binary") : qsTr("Received")
                                color: win.subdued
                                font.pixelSize: 11
                            }
                            Caption {
                                width: parent.width
                                text: parent.entry?.text || ""
                                font.family: win.mono
                                font.pixelSize: 12
                                wrapMode: Text.WrapAnywhere
                            }
                        }
                    }
                    Caption {
                        anchors.centerIn: parent
                        visible: socketLog.count === 0
                        text: qsTr("No messages yet")
                        color: win.subdued
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Choice {
                        model: [qsTr("Text"), qsTr("Hex")]
                        implicitHeight: 36
                        currentIndex: pane.entry?.socketBinary ? 1 : 0
                        onActivated: win.updateTab(pane.tabId, {
                            socketBinary: currentIndex === 1
                        }, false)
                    }
                    Entry {
                        id: messageBox
                        objectName: "webSocketMessage"
                        Layout.fillWidth: true
                        implicitHeight: 36
                        hint: pane.entry?.socketBinary ? qsTr("Hexadecimal message") : qsTr("Message")
                        text: pane.entry?.socketInput || ""
                        onTextEdited: win.updateTab(pane.tabId, {
                            socketInput: text
                        }, false)
                        onAccepted: pane.sendSocketMessage()
                    }
                    Btn {
                        text: qsTr("Send")
                        enabled: pane.socketState === "connected" && messageBox.length > 0
                        onClicked: pane.sendSocketMessage()
                    }
                }
            }
        }
    }

    Menu {
        id: groupMenu
        property var target: null
        popupType: Popup.Item
        enter: Appear {}
        exit: Transition {}

        function show(item, position) {
            target = item.modelData;
            popup(item, position);
        }
        MenuItem {
            objectName: "add-request-" + (groupMenu.target?.id || "")
            text: qsTr("Add new request")
            onTriggered: Qt.callLater(win.openCreateRequest, groupMenu.target)
        }
        MenuItem {
            objectName: "add-folder-" + (groupMenu.target?.id || "")
            text: qsTr("New folder")
            onTriggered: Qt.callLater(newFolder.start, groupMenu.target)
        }
        MenuItem {
            objectName: "rename-collection-" + (groupMenu.target?.id || "")
            text: qsTr("Rename collection")
            visible: groupMenu.target?.depth === 0
            onTriggered: Qt.callLater(newGroup.start, groupMenu.target)
        }
    }

    component RequestForm: ColumnLayout {
        id: form
        property int section: 0
        property bool loading: false
        property bool canSend: false
        property bool compact: false
        property bool sending: false
        property string socketState: "disconnected"
        readonly property bool webSocket: win.isWebSocket(url)
        readonly property bool socketBusy: socketState !== "disconnected"
        onWebSocketChanged: if (webSocket && section === 2)
            section = 0
        property string viewKey: ""
        signal activated
        signal cancelRequested
        signal connectRequested
        property string filePath: ""
        property string bodyText: ""
        property int fileRow: -1
        readonly property string url: urlField.text
        readonly property bool pickingFile: filePicker.visible
        signal edited
        signal sendRequested
        spacing: compact ? 4 : 10

        function changed() {
            if (!loading) {
                if (canSend)
                    activated();
                edited();
            }
        }
        function focusUrl(select) {
            urlField.forceActiveFocus();
            if (select)
                urlField.selectAll();
        }
        function load(d, selectedSection = 0) {
            loading = true;
            verb.currentIndex = verb.model.indexOf(d.method || "GET");
            verb.editText = d.method || "GET";
            urlField.text = backend.displayUrl(d);
            urlField.cursorPosition = 0;
            bodyText = d.body || "";
            filePath = d.file || "";
            mode.currentIndex = Math.max(0, mode.model.indexOf(d.mode));
            fill(params, backend.queryParameters(urlField.text));
            fill(headers, d.headers);
            fill(forms, d.form);
            fill(parts, d.multipart);
            section = webSocket && selectedSection === 2 ? 0 : selectedSection;
            loading = false;
        }
        function rows(model, query = false) {
            let list = [];
            for (let i = 0; i < model.count; ++i) {
                let r = model.get(i);
                if (r.key || r.value || (query && r.encoded)) {
                    const row = {
                        key: r.key,
                        value: r.value,
                        type: r.type
                    };
                    if (query)
                        row.encoded = r.encoded;
                    list.push(row);
                }
            }
            return list;
        }
        function fill(model, list) {
            const entries = list?.length ? list : [
                {
                    key: "",
                    value: ""
                }
            ];
            if (model.count > entries.length)
                model.remove(entries.length, model.count - entries.length);
            for (let i = 0; i < entries.length; ++i) {
                const row = entries[i];
                model.set(i, {
                    key: row.key,
                    value: row.value,
                    type: row.type || "text",
                    encoded: row.encoded || ""
                });
            }
        }
        function updateRow(table, index, field, value) {
            table.setProperty(index, field, value);
            if (table === params)
                params.setProperty(index, "encoded", "");
            rowsChanged(table);
        }
        function rowsChanged(table) {
            if (table === params)
                urlField.text = backend.replaceQuery(urlField.text, rows(params, true));
            changed();
        }
        function draft() {
            return {
                method: webSocket ? "GET" : verb.editText.trim(),
                url: urlField.text.trim(),
                headers: rows(headers),
                mode: mode.currentText,
                body: bodyText,
                form: rows(forms),
                multipart: rows(parts),
                file: filePath
            };
        }
        ListModel {
            id: params
        }
        ListModel {
            id: headers
        }
        ListModel {
            id: forms
        }
        ListModel {
            id: parts
        }
        Files.FileDialog {
            id: filePicker
            title: qsTr("Choose file")
            onAccepted: {
                let path = backend.localPath(selectedFile);
                if (form.fileRow < 0)
                    form.filePath = path;
                else
                    parts.setProperty(form.fileRow, "value", path);
                form.changed();
            }
        }
        RowLayout {
            Layout.topMargin: 7
            Layout.fillWidth: true
            spacing: 6
            Choice {
                id: verb
                objectName: "httpMethod"
                visible: !form.webSocket
                Layout.preferredWidth: 118
                implicitHeight: 42
                editable: true
                Accessible.name: qsTr("HTTP method")
                model: ["GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS", "TRACE", "CONNECT"]
                font.family: win.mono
                font.bold: true
                onEditTextChanged: form.changed()
            }
            Caption {
                visible: form.webSocket
                text: "WebSocket"
                color: theme.accent
            }
            Entry {
                id: urlField
                readOnly: form.socketBusy
                objectName: !form.canSend ? "createUrlField" : form.viewKey === win.activeTabId ? "urlField" : "url-" + form.viewKey
                Layout.fillWidth: true
                implicitHeight: 42
                font.family: win.mono
                hint: form.webSocket ? qsTr("wss://api.example.com/socket") : qsTr("https://api.example.com/resource")
                onTextEdited: {
                    form.fill(params, backend.queryParameters(text));
                    form.changed();
                }
                onActiveFocusChanged: if (activeFocus && form.canSend)
                    form.activated()
                onAccepted: {
                    if (form.canSend && !form.sending && !form.socketBusy) {
                        if (form.webSocket)
                            form.connectRequested();
                        else
                            form.sendRequested();
                    }
                }
            }
            Btn {
                visible: form.canSend
                text: form.socketState === "connected" ? qsTr("Disconnect") : form.sending || form.socketBusy ? qsTr("Cancel") : form.webSocket ? qsTr("Connect") : qsTr("Send")
                enabled: form.socketState !== "closing" && !(form.webSocket && form.sending)
                objectName: "requestAction"
                primary: true
                implicitHeight: 42
                implicitWidth: form.webSocket ? 110 : 88
                onClicked: {
                    if (form.sending || form.socketBusy)
                        form.cancelRequested();
                    else if (form.webSocket)
                        form.connectRequested();
                    else
                        form.sendRequested();
                }
            }
        }
        RowLayout {
            Layout.topMargin: 6
            spacing: 4
            Repeater {
                model: [qsTr("Parameters"), qsTr("Headers"), qsTr("Body")]
                Tab {
                    required property int index
                    required property string modelData
                    objectName: "requestEditorTab-" + index
                    text: modelData
                    visible: index !== 2 || !form.webSocket
                    chosen: form.section === index
                    onClicked: form.section = index
                }
            }
        }
        Rule {}
        RowLayout {
            visible: form.section === 2
            Caption {
                text: qsTr("Body type")
                color: win.subdued
            }
            Choice {
                id: mode
                objectName: "requestBodyMode"
                implicitHeight: 38
                Layout.preferredWidth: 160
                model: ["None", "JSON", "Text", "Form", "Multipart", "File"]
                onActivated: form.changed()
            }
        }
        Item {
            id: editor
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: 155
            Layout.minimumHeight: form.compact ? 58 : 90
            readonly property bool pairMode: form.section < 2 || ["Form", "Multipart"].includes(mode.currentText)
            ColumnLayout {
                id: grid
                enabled: !form.socketBusy
                anchors.fill: parent
                visible: editor.pairMode
                spacing: 4
                property var table: form.section === 0 ? params : form.section === 1 ? headers : mode.currentText === "Multipart" ? parts : forms
                RowLayout {
                    Layout.fillWidth: true
                    Caption {
                        text: form.section === 0 ? qsTr("Query parameters") : form.section === 1 ? qsTr("Request headers") : qsTr("Form fields")
                        Layout.fillWidth: true
                        font.weight: Font.Medium
                    }
                    Btn {
                        objectName: "addParameterRow"
                        text: qsTr("+  Add row")
                        quiet: true
                        onClicked: grid.table.append({
                            key: "",
                            value: "",
                            type: "text",
                            encoded: ""
                        })
                    }
                }
                ListView {
                    id: pairList
                    header: Item {
                        height: 8
                    }
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 9
                    model: grid.table
                    ScrollBar.vertical: ScrollBar {}
                    delegate: RowLayout {
                        id: pair
                        required property int index
                        required property string key
                        required property string value
                        required property string type
                        width: pairList.width - 9
                        spacing: 5
                        Entry {
                            Layout.fillWidth: true
                            Layout.preferredWidth: 110
                            hint: qsTr("Key")
                            text: pair.key
                            objectName: "parameterKey-" + pair.index
                            onTextEdited: form.updateRow(grid.table, pair.index, "key", text)
                        }
                        Choice {
                            visible: grid.table === parts
                            model: ["text", "file"]
                            currentIndex: pair.type === "file" ? 1 : 0
                            implicitHeight: 40
                            Layout.preferredWidth: 83
                            onActivated: {
                                parts.setProperty(pair.index, "type", currentText);
                                form.changed();
                            }
                        }
                        Entry {
                            Layout.fillWidth: true
                            Layout.preferredWidth: 180
                            hint: pair.type === "file" ? qsTr("File path") : qsTr("Value")
                            text: pair.value
                            objectName: "parameterValue-" + pair.index
                            onTextEdited: form.updateRow(grid.table, pair.index, "value", text)
                        }
                        Btn {
                            visible: grid.table === parts && pair.type === "file"
                            text: "…"
                            Accessible.name: qsTr("Choose file")
                            onClicked: {
                                form.fileRow = pair.index;
                                filePicker.open();
                            }
                        }
                        Btn {
                            quiet: true
                            text: "×"
                            Accessible.name: qsTr("Remove row")
                            onClicked: {
                                grid.table.remove(pair.index);
                                form.rowsChanged(grid.table);
                            }
                        }
                    }
                }
            }
            ScrollView {
                id: bodyEditor
                anchors.fill: parent
                visible: form.section === 2 && ["Text", "JSON"].includes(mode.currentText)
                clip: true
                TextArea {
                    objectName: "requestBodyText"
                    text: bodyEditor.visible && !form.loading ? form.bodyText : ""
                    font.family: win.mono
                    wrapMode: TextEdit.WrapAnywhere
                    selectByMouse: true
                    placeholderText: mode.currentText === "JSON" ? '{ "key": "value" }' : qsTr("Request body")
                    onTextChanged: {
                        if (bodyEditor.visible && !form.loading && text !== form.bodyText) {
                            form.bodyText = text;
                            form.changed();
                        }
                    }
                }
            }
            RowLayout {
                anchors.top: parent.top
                width: parent.width
                visible: form.section === 2 && mode.currentText === "File"
                Entry {
                    Layout.fillWidth: true
                    hint: qsTr("File path")
                    text: form.filePath
                    onTextEdited: {
                        form.filePath = text;
                        form.changed();
                    }
                }
                Btn {
                    text: qsTr("Choose file")
                    onClicked: {
                        form.fileRow = -1;
                        filePicker.open();
                    }
                }
            }
            Caption {
                anchors.centerIn: parent
                visible: form.section === 2 && mode.currentText === "None"
                text: qsTr("This request has no body.")
                color: win.subdued
            }
        }
    }

    component Sheet: Dialog {
        id: sheet
        enter: Appear {}
        exit: Disappear {}
        Overlay.modal: Rectangle {
            color: "#88000000"
        }
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        width: 400
        header: Caption {
            visible: !!sheet.title
            text: sheet.title
            elide: Text.ElideRight
            font.pixelSize: 22
            font.weight: Font.DemiBold
            padding: 24
            bottomPadding: 0
        }
        footer: DialogButtonBox {
            visible: count > 0
            background: Item {}
            rightPadding: 18
            bottomPadding: 12
        }
        background: Rectangle {
            color: win.panel
            radius: 8
            border.color: win.line
        }
    }
    Sheet {
        id: newGroup
        objectName: "collectionNameDialog"
        property string targetId: ""
        title: targetId ? qsTr("Rename collection") : qsTr("New collection")

        function start(entry) {
            targetId = entry?.id || "";
            groupName.text = entry?.name || "";
            open();
        }
        standardButtons: Dialog.Cancel | Dialog.Ok
        onOpened: {
            standardButton(Dialog.Ok).enabled = Qt.binding(() => groupName.text.trim().length > 0);
            groupName.forceActiveFocus();
            groupName.selectAll();
        }
        contentItem: Entry {
            id: groupName
            hint: qsTr("Collection name")
            onAccepted: if (text.trim())
                newGroup.accept()
        }
        onAccepted: {
            if (targetId) {
                if (backend.renameCollection(targetId, groupName.text))
                    win.notice = "";
            } else if (backend.addCollection(groupName.text)) {
                win.selectDestination(win.destinations.find(entry => entry.id === win.groups[win.groups.length - 1].id), true);
                win.notice = "";
            }
        }
    }
    Sheet {
        id: saveDialog
        objectName: "saveDialog"
        property string tabKey: ""
        title: qsTr("Save request")
        standardButtons: Dialog.Save | Dialog.Cancel
        onOpened: {
            standardButton(Dialog.Save).enabled = Qt.binding(() => saveName.text.trim().length > 0 && destination.currentIndex >= 0);
            saveName.forceActiveFocus();
            saveName.selectAll();
        }
        contentItem: ColumnLayout {
            Entry {
                id: saveName
                objectName: "saveName"
                Layout.fillWidth: true
                hint: qsTr("Request name")
                onAccepted: if (text.trim())
                    saveDialog.accept()
            }
            Choice {
                id: destination
                Layout.fillWidth: true
                model: win.destinations
                textRole: "path"
                Accessible.name: qsTr("Collection")
            }
        }
        onAccepted: {
            let d = Object.assign({}, win.tab(tabKey)?.draft);
            d.id = backend.newId();
            d.name = saveName.text.trim();
            let groupIndex = destination.currentIndex;
            let g = win.destinations[groupIndex];
            if (g && backend.saveRequest(g.id, d)) {
                win.updateTab(tabKey, {
                    draft: d,
                    owner: g.id,
                    dirty: false
                });
                win.selectDestination(g, true);
                win.notice = qsTr("Request saved");
            }
        }
    }
    Sheet {
        id: newFolder
        objectName: "newFolderDialog"
        property var target: null
        title: qsTr("New folder")
        standardButtons: Dialog.Cancel | Dialog.Ok

        function start(entry) {
            target = entry;
            folderName.clear();
            open();
        }
        onOpened: {
            standardButton(Dialog.Ok).enabled = Qt.binding(() => folderName.text.trim().length > 0);
            folderName.forceActiveFocus();
        }
        contentItem: ColumnLayout {
            spacing: 16
            Caption {
                Layout.fillWidth: true
                text: newFolder.target?.path || ""
                color: win.subdued
                elide: Text.ElideRight
            }
            Entry {
                id: folderName
                Layout.fillWidth: true
                hint: qsTr("Folder name")
                onAccepted: if (text.trim())
                    newFolder.accept()
            }
        }
        onAccepted: if (backend.addFolder(target.id, folderName.text)) {
            win.selectDestination(target, true);
            win.notice = qsTr("Folder created");
        }
    }
    Sheet {
        id: createRequest
        objectName: "createRequestDialog"
        property var target: null
        property string error: ""
        title: qsTr("New request")
        width: Math.min(win.width - 64, 680)
        onOpened: createName.forceActiveFocus()

        function saveRequest() {
            const request = Object.assign(createForm.draft(), {
                id: backend.newId(),
                name: createName.text.trim()
            });
            if (!backend.saveRequest(target.id, request)) {
                error = backend.issue;
                return;
            }
            win.selectDestination(target, true);
            win.openRequest(request, target.id);
            win.notice = qsTr("Request saved");
            close();
        }
        contentItem: ColumnLayout {
            spacing: 16
            Caption {
                Layout.fillWidth: true
                text: createRequest.target?.path || ""
                color: win.subdued
                elide: Text.ElideRight
            }
            Entry {
                id: createName
                objectName: "createRequestName"
                Layout.fillWidth: true
                hint: qsTr("Request name")
                onAccepted: createForm.focusUrl(false)
            }
            RequestForm {
                id: createForm
                Layout.fillWidth: true
                Layout.preferredHeight: 280
            }
            Caption {
                Layout.fillWidth: true
                visible: !!createRequest.error
                text: createRequest.error
                wrapMode: Text.Wrap
            }
        }
        footer: Item {
            implicitHeight: 54
            RowLayout {
                anchors.right: parent.right
                anchors.rightMargin: 24
                Btn {
                    text: qsTr("Cancel")
                    onClicked: createRequest.reject()
                }
                Btn {
                    objectName: "createRequestSave"
                    text: qsTr("Save")
                    primary: true
                    enabled: !!createName.text.trim()
                    onClicked: createRequest.saveRequest()
                }
            }
        }
    }
    Sheet {
        id: discard
        title: qsTr("Close tab and discard changes?")
        standardButtons: Dialog.Discard | Dialog.Cancel
        onDiscarded: {
            win.removeTab(win.tabToClose);
            close();
        }
    }

    Files.FileDialog {
        id: importPicker
        title: qsTr("Import collection")
        nameFilters: ["Postman collection (*.json)"]
        onAccepted: if (backend.importCollection(selectedFile)) {
            win.selectDestination(win.destinations.find(entry => entry.id === win.groups[win.groups.length - 1].id), true);
            win.notice = qsTr("Collection imported");
        }
    }
    Files.FileDialog {
        id: exportPicker
        title: qsTr("Export collection")
        fileMode: Files.FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["Postman collection (*.json)"]
        onAccepted: if (backend.exportCollection(win.collection.id, selectedFile))
            win.notice = qsTr("Collection exported")
    }
}

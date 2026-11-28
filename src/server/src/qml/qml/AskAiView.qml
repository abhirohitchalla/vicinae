import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Dialogs
import Vicinae

Item {
    id: root
    required property var host

    // Set this to false if you want to completely remove/hide the AI response copy feature
    readonly property bool enableCopyFeature: true

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8

        ListView {
            id: chatList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 10
            model: root.host.messages

            onCountChanged: Qt.callLater(() => chatList.positionViewAtEnd())

            delegate: Item {
                width: chatList.width
                height: bubble.implicitHeight + 8

                readonly property bool isUser: modelData.role === "user"

                Rectangle {
                    id: bubble
                    width: Math.min(chatList.width * 0.85, Math.max(72, messageText.implicitWidth + 24))
                    implicitHeight: messageText.implicitHeight + 16
                    height: implicitHeight
                    anchors.right: isUser ? parent.right : undefined
                    anchors.left: isUser ? undefined : parent.left
                    radius: 10
                    color: isUser ? Theme.accent : Config.withAlpha(Theme.foreground, 0.06)

                    TextEdit {
                        id: messageText
                        anchors.fill: parent
                        anchors.margins: 8
                        text: modelData.content
                        wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                        color: isUser ? Theme.listItemSelectionFg : Theme.foreground
                        font.family: Theme.fontFamily
                        readOnly: true
                        selectByMouse: root.enableCopyFeature
                        selectionColor: Config.withAlpha(Theme.accent, 0.4)
                        selectedTextColor: color
                    }

                    ViciButton {
                        visible: !isUser && root.enableCopyFeature
                        icon: "copy"
                        variant: "ghost"
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: 4
                        width: 24
                        height: 24

                        // Small micro-animation for clicking
                        Behavior on opacity {
                            NumberAnimation {
                                duration: 150
                            }
                        }
                        opacity: hovered ? 1.0 : 0.4

                        onClicked: {
                            root.host.copyToClipboard(modelData.content);
                        }
                    }
                }
            }

            footer: Item {
                width: chatList.width
                height: root.host.loading ? 28 : 0
                visible: root.host.loading

                RowLayout {
                    anchors.left: parent.left
                    spacing: 6
                    Text {
                        text: qsTr("Thinking...")
                        color: Theme.textMuted
                        font.family: Theme.fontFamily
                        font.italic: true
                    }
                }
            }
        }

        RowLayout {
            visible: root.host.listening
            Layout.fillWidth: true
            spacing: 6

            Rectangle {
                width: 8
                height: 8
                radius: 4
                color: "#e05252"

                SequentialAnimation on opacity {
                    running: root.host.listening
                    loops: Animation.Infinite
                    NumberAnimation {
                        to: 0.3
                        duration: 700
                    }
                    NumberAnimation {
                        to: 1.0
                        duration: 700
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                text: qsTr("Listening to the call. Answers appear when someone finishes asking a question.")
                color: Theme.textMuted
                font.family: Theme.fontFamily
                elide: Text.ElideRight
            }
        }

        Text {
            visible: root.host.errorText !== ""
            text: root.host.errorText
            color: "#e05252"
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            font.family: Theme.fontFamily
        }

        RowLayout {
            visible: root.host.imageInputEnabled
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: qsTr("Gemini model")
                color: Theme.textMuted
                font.family: Theme.fontFamily
            }

            ComboBox {
                id: modelPicker
                Layout.fillWidth: true
                enabled: !root.host.loading
                textRole: "label"
                valueRole: "value"
                model: ListModel {
                    ListElement {
                        label: "Gemini 3.8 Flash"
                        value: "gemini-3.8-flash"
                    }
                    ListElement {
                        label: "Gemini 3.7 Flash"
                        value: "gemini-3.7-flash"
                    }
                    ListElement {
                        label: "Gemini 3.6 Flash"
                        value: "gemini-3.6-flash"
                    }
                    ListElement {
                        label: "Gemini 3.5 Flash"
                        value: "gemini-3.5-flash"
                    }
                    ListElement {
                        label: "Gemini 3.5 Flash-Lite"
                        value: "gemini-3.5-flash-lite"
                    }
                    ListElement {
                        label: "Gemini 3.1 Pro Preview"
                        value: "gemini-3.1-pro-preview"
                    }
                    ListElement {
                        label: "Gemini 3.1 Flash-Lite"
                        value: "gemini-3.1-flash-lite"
                    }
                    ListElement {
                        label: "Gemini 2.5 Pro"
                        value: "gemini-2.5-pro"
                    }
                    ListElement {
                        label: "Gemini 2.5 Flash"
                        value: "gemini-2.5-flash"
                    }
                    ListElement {
                        label: "Gemini 2.5 Flash-Lite"
                        value: "gemini-2.5-flash-lite"
                    }
                }
                currentIndex: {
                    for (let index = 0; index < count; index++) {
                        if (valueAt(index) === root.host.currentModel)
                            return index;
                    }
                    return 0;
                }
                onActivated: index => root.host.setGeminiModel(valueAt(index))
            }
        }

        Flow {
            visible: root.host.documents.length > 0
            Layout.fillWidth: true
            spacing: 6

            Text {
                height: 24
                verticalAlignment: Text.AlignVCenter
                text: root.host.documentTokens > 0 ? qsTr("Documents (~%1k tokens per question):").arg(Math.max(1, Math.round(root.host.documentTokens / 1000))) : qsTr("Documents:")
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: 11
            }

            Repeater {
                model: root.host.documents

                delegate: Rectangle {
                    height: 24
                    width: docRow.implicitWidth + 12
                    radius: 6
                    color: Config.withAlpha(Theme.foreground, 0.06)

                    RowLayout {
                        id: docRow
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        spacing: 2

                        Text {
                            Layout.maximumWidth: 180
                            text: modelData.isFile ? qsTr("%1 (scanned)").arg(modelData.name) : modelData.name
                            color: Theme.foreground
                            elide: Text.ElideMiddle
                            font.family: Theme.fontFamily
                            font.pixelSize: 11
                        }

                        ViciButton {
                            icon: "xmark"
                            variant: "ghost"
                            iconSize: 10
                            Layout.preferredWidth: 18
                            Layout.preferredHeight: 18
                            onClicked: root.host.removeDocument(index)
                        }
                    }
                }
            }
        }

        ViciDivider {
            Layout.fillWidth: true
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: Math.min(120, Math.max(40, input.contentHeight + 20))
                radius: 8
                color: Config.withAlpha(Theme.foreground, 0.05)
                border.width: 1
                border.color: Config.withAlpha(Theme.mainWindowBorder, 1)

                ScrollView {
                    anchors.fill: parent
                    anchors.margins: 8
                    clip: true

                    TextArea {
                        id: input
                        wrapMode: TextArea.Wrap
                        placeholderText: qsTr("Ask your local model anything...")
                        color: Theme.foreground
                        placeholderTextColor: Theme.textPlaceholder
                        font.family: Theme.fontFamily
                        background: null
                        selectByMouse: true

                        Keys.onPressed: event => {
                            if (event.matches(StandardKey.Paste) && root.host.pasteImage()) {
                                event.accepted = true;
                                return;
                            }
                            if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !(event.modifiers & Qt.ShiftModifier)) {
                                event.accepted = true;
                                root.host.sendMessage(input.text);
                                input.text = "";
                            }
                        }
                    }
                }
            }

            ViciButton {
                visible: root.host.listeningSupported
                text: root.host.listening ? qsTr("Stop") : qsTr("Listen")
                variant: root.host.listening ? "primary" : "secondary"
                onClicked: root.host.toggleListening()
            }

            ViciButton {
                visible: root.host.listening
                text: qsTr("Answer now")
                variant: "secondary"
                enabled: !root.host.loading
                onClicked: root.host.answerNow()
            }

            ViciButton {
                icon: "blank-document"
                variant: "secondary"
                onClicked: documentPicker.open()
            }

            ViciButton {
                visible: root.host.imageInputEnabled
                icon: "paperclip"
                variant: "secondary"
                enabled: !root.host.loading
                onClicked: imagePicker.open()
            }

            ViciButton {
                text: qsTr("Send")
                variant: "primary"
                enabled: !root.host.loading
                onClicked: {
                    root.host.sendMessage(input.text);
                    input.text = "";
                }
            }
        }

        ListView {
            visible: root.host.imageInputEnabled && root.host.attachedImages.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: 70
            orientation: ListView.Horizontal
            spacing: 8
            clip: true
            model: root.host.attachedImages

            delegate: Rectangle {
                width: 200
                height: 70
                radius: 6
                color: Config.withAlpha(Theme.foreground, 0.05)

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 4
                    spacing: 4

                    Image {
                        source: modelData.preview
                        fillMode: Image.PreserveAspectFit
                        sourceSize.width: 50
                        sourceSize.height: 50
                        Layout.preferredWidth: 50
                        Layout.preferredHeight: 50
                    }

                    Text {
                        Layout.fillWidth: true
                        text: modelData.name
                        color: Theme.foreground
                        elide: Text.ElideRight
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                    }

                    ViciButton {
                        icon: "xmark"
                        variant: "ghost"
                        onClicked: root.host.clearAttachedImage(index)
                    }
                }
            }
        }
    }

    FileDialog {
        id: documentPicker
        title: qsTr("Add reference documents")
        fileMode: FileDialog.OpenFiles
        nameFilters: [qsTr("Documents (*.pdf *.docx *.doc *.rtf *.odt *.txt *.md *.csv *.json *.html)"), qsTr("All files (*)")]
        onAccepted: root.host.addDocuments(selectedFiles)
    }

    FileDialog {
        id: imagePicker
        title: qsTr("Choose an image")
        nameFilters: [qsTr("Images (*.png *.jpg *.jpeg *.webp *.gif)")]
        onAccepted: root.host.attachImage(selectedFile)
    }

    Component.onCompleted: input.forceActiveFocus()
}

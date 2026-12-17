import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import WFVIEW 1.0

// Automatic / Untranslated / chosen-language radio buttons for
// Interface.Language. Bind code to the setting and handle the user's pick in
// onChosen. With liveApply, a pick also switches the running UI language;
// without it the parent decides, and calls resync() if the pick is dropped.
GridLayout {
    id: chooser

    property string code: Language.autoCode
    property bool horizontal: false
    property bool liveApply: true

    signal chosen(string code)

    flow: horizontal ? GridLayout.LeftToRight : GridLayout.TopToBottom
    rows: horizontal ? 1 : 3
    columns: horizontal ? 3 : 1
    rowSpacing: 8
    columnSpacing: 16

    property bool _ready: false

    function _indexOf(c) {
        const list = Language.availableLanguages
        for (let i = 0; i < list.length; ++i) {
            if (list[i].code === c)
                return i
        }
        return -1
    }

    // RadioButton clicks break checked bindings, so set the state directly.
    // The drop-down keeps its last language while another choice is active,
    // starting from the detected one, so its radio button can reselect it.
    function _show(c) {
        const isAuto = c === "" || c === Language.autoCode
        const isNone = c === Language.noneCode
        autoRadio.checked = isAuto
        noneRadio.checked = isNone
        languageRadio.checked = !isAuto && !isNone
        if (languageRadio.checked)
            languageCombo.currentIndex = _indexOf(c)
        else if (languageCombo.currentIndex < 0)
            languageCombo.currentIndex = _indexOf(Language.detectedCode)
    }

    // Show the bound code again, for example after a pick was cancelled.
    function resync() {
        _show(code)
    }

    function _pick(c) {
        if (c === code) {
            resync()
            return
        }
        // Show the pick while the parent handles it (it may ask first).
        _show(c)
        chosen(c)
        if (liveApply) {
            _pending = c
            Qt.callLater(_applyPending)
        }
    }

    function _pickListed() {
        const i = languageCombo.currentIndex
        if (i >= 0)
            _pick(Language.availableLanguages[i].code)
        else
            languageCombo.popup.open()
    }

    // Deferred: retranslating re-evaluates bindings, so not from inside the
    // click handler that triggered it.
    property string _pending
    function _applyPending() {
        Language.apply(_pending)
    }

    onCodeChanged: if (_ready) resync()

    Component.onCompleted: {
        _ready = true
        resync()
    }

    RadioButton {
        id: autoRadio
        autoExclusive: false
        text: qsTr("Automatic (detected language is %1)").arg(Language.detectedLanguageName)
        Accessible.name: qsTr("Automatic language, detected %1").arg(Language.detectedLanguageName)
        onClicked: chooser._pick(Language.autoCode)
    }

    RadioButton {
        id: noneRadio
        autoExclusive: false
        text: qsTr("Untranslated (English)")
        onClicked: chooser._pick(Language.noneCode)
    }

    RowLayout {
        spacing: 4

        RadioButton {
            id: languageRadio
            autoExclusive: false
            text: qsTr("Language:")
            Accessible.name: qsTr("Use the language chosen in the list")
            onClicked: chooser._pickListed()
        }

        // Widest language name, so the drop-down fits every entry. (Qt 6 has
        // ComboBox.WidestText, but wfview still builds with Qt 5.)
        TextMetrics {
            id: comboTextMetrics
            font: languageCombo.font
        }

        // Measured once, outside any binding: measuring changes the metrics'
        // text, which would loop a binding that reads it.
        property real widestName: 0
        Component.onCompleted: {
            let widest = 0
            const names = Language.availableLanguages.map(entry => entry.name)
            names.push(qsTr("Select a language..."))
            for (let i = 0; i < names.length; ++i) {
                comboTextMetrics.text = names[i]
                widest = Math.max(widest, comboTextMetrics.advanceWidth)
            }
            widestName = Math.ceil(widest)
        }

        ComboBox {
            id: languageCombo
            // Text plus the control's padding and drop-down arrow.
            Layout.preferredWidth: parent.widestName + leftPadding + rightPadding
                                   + (indicator ? indicator.width : 0) + 8
            model: Language.availableLanguages
            textRole: "name"
            displayText: currentIndex < 0 ? qsTr("Select a language...") : currentText
            Accessible.name: qsTr("Language")
            onActivated: function(index) {
                chooser._pick(Language.availableLanguages[index].code)
            }
        }

        // Closed without a pick after the radio button opened it.
        Connections {
            target: languageCombo.popup
            function onClosed() { if (languageCombo.currentIndex < 0) chooser.resync() }
        }
    }
}

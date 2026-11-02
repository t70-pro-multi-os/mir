import QtQuick 2.0
import QtQuick.Controls 2.2 as QQC2

Rectangle {
    width: column.width + 16
    height: column.height + 16

    color: "transparent"
    border.width: 1
    border.color: "black"

    property QtObject screen: null

    function modeToString(mode) {
        return mode ? mode.size.width + " x " + mode.size.height + "    (" + mode.refreshRate + "Hz)" : "";
    }

    Column {
        id: column
        anchors.centerIn: parent
        spacing: 10

        QQC2.Label {
            text: screen.name
        }

        Column {
            QQC2.Label { text: "Used" }
            QQC2.CheckBox { id: useChecked; checked: screen.used; }
        }

        QQC2.Label {
            text: "Mode"
        }

        QQC2.ComboBox {
            id: currentMode
            width: 240

            model: screen.availableModes
            displayText: modeToString(model[currentIndex])

            delegate: QQC2.ItemDelegate {
                width: currentMode.width
                text: modeToString(modelData)
                highlighted: currentMode.highlightedIndex === index
            }
            currentIndex: screen.currentModeIndex
        }

        QQC2.Label {
            text: "scale"
        }

        QQC2.Slider {
            id: slider
            width: 240
            from: 1
            to: 4
            stepSize: 1
            snapMode: QQC2.Slider.SnapAlways
            value: screen.scale
        }

        QQC2.Button {
            text: "Apply"
            onClicked: {
                var config = screen.beginConfiguration();

                config.used = useChecked.checked;
                config.currentModeIndex = currentMode.currentIndex;
                config.scale = slider.value;

                screen.applyConfiguration(config);

                // Fix up control bindings
                useChecked.checked = Qt.binding(function() { return screen.used; });
                currentMode.currentIndex = Qt.binding(function() { return screen.currentModeIndex; });
                slider.value = Qt.binding(function() { return screen.scale; });
            }
        }
    }
}

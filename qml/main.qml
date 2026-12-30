// The whole screen of the unit, see-through. Only the background and the touches are here; all the rest is
// drawn over it in C (core/browse.c, core/draw.c). src/shell.cpp sets the properties.
import QtQuick 2.0

Item {
    id: plane
    width: 768; height: 1024

    property int safeX: 0
    property int safeY: 0
    property int safeWidth: 0
    property int safeHeight: 0
    property int freeY: 0                         // above it a press is for the unit, which folds the app in
    signal finger(int kind, int x, int y)         // 0 down, 1 up, 2 moved

    Rectangle {
        x: plane.safeX; y: plane.safeY; width: plane.safeWidth; height: plane.safeHeight
        color: "#0b0d12"
    }
    MouseArea {
        x: plane.safeX; y: plane.freeY; width: plane.safeWidth; height: plane.safeY + plane.safeHeight - plane.freeY
        onPressed: plane.finger(0, x + mouse.x, y + mouse.y)
        onPositionChanged: plane.finger(2, x + mouse.x, y + mouse.y)
        onReleased: plane.finger(1, x + mouse.x, y + mouse.y)
        onCanceled: plane.finger(1, -1000, -1000)
    }
}

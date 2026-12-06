import QtQuick
import qs.services

Rectangle {
	width: Style.pillWidth
	height: col.implicitHeight + 16
	radius: width / 2
	color: Style.container

	Column {
		id: col
		anchors.centerIn: parent
		spacing: 6

		Icon {
			icon: Status.networkUp ? "wifi" : "wifi_off"
			fallback: Status.networkUp ? "NET" : "off"
		}
		Icon {
			icon: Status.muted ? "volume_off" : (Status.volume > 0.5 ? "volume_up" : "volume_down")
			fallback: Status.volume >= 0 ? Math.round(Status.volume * 100) + "" : "--"
		}
		Icon {
			icon: Status.battery < 0 ? "battery_unknown" : (Status.charging ? "battery_charging_full" : (Status.battery > 0.6 ? "battery_5_bar" : "battery_3_bar"))
			fallback: Status.battery >= 0 ? Math.round(Status.battery * 100) + "%" : "AC"
			color: Status.battery >= 0 && Status.battery < 0.2 ? "#ffb4ab" : Style.text
		}
	}
}

#pragma once

namespace GekkoAddon::Ui::Templates
{
	inline constexpr const char* kHudRml = R"RML(
<rml>
<head>
<style>
body, div {
	display: block;
}
body {
	margin: 0;
	padding: 0;
	width: 100%;
	height: 100%;
	font-family: "Segoe UI";
	pointer-events: none;
}
.hidden {
	display: none;
}
#lobby-layer {
	position: absolute;
	left: 0;
	top: 0;
	width: 100%;
	height: 100%;
}
.lobby-dot {
	position: absolute;
	width: 12dp;
	height: 12dp;
	border-radius: 7dp;
	background-color: #26e66b;
	border: 2dp rgba(7, 12, 9, 240);
}
.lobby-dot-core {
	position: absolute;
	left: 2dp;
	top: 2dp;
	width: 4dp;
	height: 4dp;
	border-radius: 2dp;
	background-color: rgba(210, 255, 224, 210);
}

#vs-badge {
	position: absolute;
	top: 16dp;
	left: 50%;
	width: 176dp;
	margin-left: -88dp;
	height: 28dp;
	display: flex;
	align-items: center;
	justify-content: center;
	background-color: rgba(11, 15, 22, 232);
	border-radius: 7dp;
	border: 1.2dp rgba(255, 255, 255, 30);
	border-left-width: 3.5dp;
	border-left-color: #e8c840;
	color: #eef3f8;
	font-size: 12dp;
	font-weight: bold;
}
#vs-badge.state-on {
	border-color: rgba(46, 232, 108, 130);
	border-left-color: #2ee86c;
	color: #d6ffe4;
}
#vs-badge.state-sync {
	border-color: rgba(232, 200, 64, 135);
	border-left-color: #e8c840;
	color: #fff3bf;
}
#vs-badge.state-off {
	border-color: rgba(224, 82, 82, 135);
	border-left-color: #e05252;
	color: #ffc8c8;
}

.orb {
	display: inline-block;
	width: 8dp;
	height: 8dp;
	border-radius: 4dp;
	margin-right: 7dp;
	background-color: #828c9a;
}
.orb-on {
	background-color: #2ee86c;
	border: 1dp rgba(180, 255, 206, 180);
}
.orb-sync {
	background-color: #e8c840;
	border: 1dp rgba(255, 244, 184, 175);
}
.orb-off {
	background-color: #e05252;
	border: 1dp rgba(255, 190, 190, 165);
}
.orb-gray {
	background-color: #7d8898;
	border: 1dp rgba(175, 186, 200, 120);
}

#battle-hud {
	position: absolute;
	right: 300dp;
	bottom: 8dp;
	height: 22dp;
	padding-left: 8dp;
	padding-right: 10dp;
	display: flex;
	align-items: center;
	background-color: rgba(11, 15, 22, 224);
	border-radius: 11dp;
	border: 1.2dp rgba(128, 140, 158, 115);
	color: #c8d1dc;
	font-size: 11.5dp;
	font-weight: bold;
}
#battle-hud.gekko-on {
	border-color: rgba(46, 232, 108, 180);
}
.hud-sep {
	display: inline-block;
	width: 1dp;
	height: 11dp;
	margin-right: 7dp;
	background-color: rgba(255, 255, 255, 38);
}
.eye-outer {
	display: inline-block;
	width: 12dp;
	height: 8dp;
	border-radius: 6dp;
	border: 1.4dp #9aa8b8;
	margin-right: 5dp;
	position: relative;
}
.eye-pupil {
	position: absolute;
	left: 4dp;
	top: 2dp;
	width: 4dp;
	height: 4dp;
	border-radius: 2dp;
	background-color: #c8d1dc;
}
#battle-hud.has-specs .eye-outer {
	border-color: #d6e4f2;
}
#battle-hud.has-specs .eye-pupil {
	background-color: #ffffff;
}
#room-badge {
	position: absolute;
	top: 16dp;
	right: 26dp;
	height: 26dp;
	padding-left: 10dp;
	padding-right: 12dp;
	display: flex;
	align-items: center;
	background-color: rgba(11, 15, 22, 232);
	border-radius: 7dp;
	border: 1.2dp rgba(255, 255, 255, 30);
	border-left-width: 3.5dp;
	border-left-color: #2ee86c;
	color: #eef3f8;
	font-size: 11.5dp;
	font-weight: bold;
}
#room-badge.state-on {
	border-color: rgba(46, 232, 108, 130);
	border-left-color: #2ee86c;
	color: #d6ffe4;
}
#room-badge.state-sync {
	border-color: rgba(232, 200, 64, 135);
	border-left-color: #e8c840;
	color: #fff3bf;
}
#room-badge.state-off {
	border-color: rgba(224, 82, 82, 135);
	border-left-color: #e05252;
	color: #ffc8c8;
}
#battle-spec-count {
	color: #aeb8c6;
	font-size: 12dp;
}
#battle-spec-count.has-specs {
	color: #ffffff;
}
.hidden,
#lobby-layer.hidden,
#room-badge.hidden,
#vs-badge.hidden,
#battle-hud.hidden {
	display: none;
}
</style>
</head>
<body>
	<div id="lobby-layer" class="hidden">
		<div id="ld-0" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-1" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-2" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-3" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-4" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-5" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-6" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-7" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
		<div id="ld-8" class="lobby-dot hidden"><div class="lobby-dot-core"></div></div>
	</div>

	<div id="room-badge" class="hidden state-on">
		<span id="room-dot" class="orb orb-on"></span>
		<span id="room-label">GEKKONET READY</span>
	</div>

	<div id="vs-badge" class="hidden state-sync">
		<span id="vs-dot" class="orb orb-sync"></span>
		<span id="vs-label">GEKKONET SYNC</span>
	</div>

	<div id="battle-hud" class="hidden">
		<span id="battle-dot" class="orb orb-gray"></span>
		<span class="hud-sep"></span>
		<span class="eye-outer"><span class="eye-pupil"></span></span>
		<span id="battle-spec-count">0</span>
	</div>
</body>
</rml>
)RML";

	inline constexpr const char* kSettingsRml = R"RML(
<rml>
<head>
<style>
body, div {
	display: block;
}
body {
	margin: 0;
	padding: 0;
	width: 100%;
	height: 100%;
	font-family: "Segoe UI";
}
.hidden {
	display: none;
}
#panel {
	position: absolute;
	top: 86dp;
	left: 50%;
	width: 348dp;
	margin-left: -174dp;
	background-color: rgba(11, 15, 22, 245);
	border: 1dp rgba(255, 255, 255, 28);
	border-radius: 10dp;
	overflow: hidden;
	color: #e8eef5;
	font-size: 13dp;
}
#accent-bar {
	height: 3dp;
	width: 100%;
	background-color: #2ee86c;
}
#accent-bar.off {
	background-color: #6b7688;
}
.body-pad {
	padding: 14dp 16dp 15dp 16dp;
}
.header {
	display: flex;
	justify-content: space-between;
	align-items: center;
	margin-bottom: 14dp;
}
.hdr-left {
	display: flex;
	align-items: center;
}
#hdr-orb {
	width: 10dp;
	height: 10dp;
	border-radius: 5dp;
	margin-right: 9dp;
	background-color: #2ee86c;
	border: 1dp rgba(190, 255, 212, 190);
}
#hdr-orb.off {
	background-color: #748092;
	border-color: rgba(180, 190, 205, 110);
}
.title {
	font-size: 15.5dp;
	font-weight: bold;
	color: #ffffff;
}
.subtitle {
	font-size: 10.5dp;
	color: #8290a2;
	margin-top: 1dp;
}
.hdr-right {
	display: flex;
	align-items: center;
}
#hdr-status {
	display: inline-block;
	height: 20dp;
	line-height: 20dp;
	padding-left: 8dp;
	padding-right: 8dp;
	border-radius: 10dp;
	font-size: 10dp;
	font-weight: bold;
	margin-right: 8dp;
}
#hdr-status.on {
	background-color: rgba(46, 232, 108, 36);
	border: 1dp rgba(46, 232, 108, 150);
	color: #8effb4;
}
#hdr-status.off {
	background-color: rgba(130, 142, 160, 32);
	border: 1dp rgba(130, 142, 160, 110);
	color: #aeb8c6;
}
#btn-close {
	display: inline-block;
	width: 24dp;
	height: 24dp;
	line-height: 22dp;
	text-align: center;
	border-radius: 6dp;
	background-color: rgba(255, 255, 255, 14);
	border: 1dp rgba(255, 255, 255, 20);
	color: #c2ccd8;
	font-size: 12dp;
	font-weight: bold;
	cursor: pointer;
}
#btn-close:hover {
	background-color: rgba(224, 82, 82, 190);
	border-color: rgba(255, 140, 140, 180);
	color: #ffffff;
}

.card {
	background-color: rgba(20, 26, 36, 230);
	border: 1dp rgba(255, 255, 255, 16);
	border-radius: 8dp;
	padding: 4dp 12dp;
	margin-bottom: 10dp;
}
.row {
	display: flex;
	justify-content: space-between;
	align-items: center;
	padding-top: 9dp;
	padding-bottom: 9dp;
}
.row-border {
	border-top: 1dp rgba(255, 255, 255, 14);
}
.row-title {
	font-size: 13dp;
	font-weight: bold;
	color: #edf2f7;
}
.row-desc {
	font-size: 10.5dp;
	color: #7e8c9e;
	margin-top: 1dp;
}

.switch {
	display: block;
	width: 42dp;
	height: 22dp;
	border-radius: 11dp;
	position: relative;
	cursor: pointer;
	border: 1dp rgba(255, 255, 255, 24);
}
.switch.on {
	background-color: #28d965;
	border-color: rgba(160, 255, 194, 150);
}
.switch.off {
	background-color: rgba(68, 78, 94, 210);
	border-color: rgba(255, 255, 255, 24);
}
.switch-thumb {
	position: absolute;
	top: 2dp;
	width: 16dp;
	height: 16dp;
	border-radius: 8dp;
	background-color: #ffffff;
}
.switch.on .switch-thumb {
	left: 22dp;
}
.switch.off .switch-thumb {
	left: 2dp;
	background-color: #cfd8e3;
}

.info-strip {
	display: flex;
	justify-content: space-between;
	margin-bottom: 2dp;
}
.chip {
	width: 152dp;
	background-color: rgba(17, 23, 33, 215);
	border: 1dp rgba(255, 255, 255, 14);
	border-radius: 6dp;
	padding: 6dp 9dp;
}
.chip-k {
	font-size: 9.5dp;
	color: #778598;
}
.chip-v {
	font-size: 11.5dp;
	font-weight: bold;
	color: #d7e2ee;
	margin-top: 1dp;
}

#dev-section {
	margin-top: 12dp;
	padding-top: 10dp;
	border-top: 1dp rgba(255, 255, 255, 22);
}
.dev-title {
	font-size: 10dp;
	font-weight: bold;
	color: #7d8da2;
	margin-bottom: 7dp;
}
.dev-bar {
	display: flex;
	justify-content: space-between;
}
.dev-btn {
	display: inline-block;
	width: 74dp;
	height: 23dp;
	line-height: 23dp;
	text-align: center;
	border-radius: 5dp;
	background-color: rgba(255, 255, 255, 14);
	border: 1dp rgba(255, 255, 255, 22);
	color: #c2ccd8;
	font-size: 10.5dp;
	font-weight: bold;
	cursor: pointer;
}
.dev-btn:hover {
	background-color: rgba(255, 255, 255, 28);
	color: #ffffff;
}
.dev-btn.active {
	background-color: rgba(46, 232, 108, 48);
	border-color: rgba(46, 232, 108, 195);
	color: #b8ffd0;
}
</style>
</head>
<body>
	<div id="panel">
		<div id="accent-bar"></div>
		<div class="body-pad">
			<div class="header">
				<div class="hdr-left">
					<div id="hdr-orb"></div>
					<div>
						<div class="title">GekkoNet</div>
						<div class="subtitle">Rollback Netcode - by Zanaylo</div>
					</div>
				</div>
				<div class="hdr-right">
					<span id="hdr-status" class="on">ACTIVE</span>
					<span id="btn-close">X</span>
				</div>
			</div>

			<div class="card">
				<div class="row">
					<div>
						<div class="row-title">Enable GekkoNet</div>
						<div class="row-desc">Auto fallback to vanilla GGPO</div>
					</div>
					<div id="btn-enabled" class="switch on"><div class="switch-thumb"></div></div>
				</div>
				<div class="row row-border">
					<div>
						<div class="row-title">Status Notifications</div>
						<div class="row-desc">Toast when match starts</div>
					</div>
					<div id="btn-toast" class="switch on"><div class="switch-thumb"></div></div>
				</div>
			</div>

			<div class="info-strip">
				<div class="chip">
					<div class="chip-k">ROLLBACK ENGINE</div>
					<div class="chip-v">Automatic</div>
				</div>
				<div class="chip">
					<div class="chip-k">INPUT DELAY</div>
					<div class="chip-v">Game Native</div>
				</div>
			</div>

			<div id="dev-section" class="hidden">
				<div class="dev-title">DEV - HUD PREVIEW</div>
				<div class="dev-bar">
					<span id="prev-0" class="dev-btn active">OFF</span>
					<span id="prev-1" class="dev-btn">ON</span>
					<span id="prev-2" class="dev-btn">SYNC</span>
					<span id="prev-3" class="dev-btn">FALLBACK</span>
				</div>
			</div>
		</div>
	</div>
</body>
</rml>
)RML";
}

# DiPlay → DiPlay за Linux: карта на пренасянето

Всички 476 Kotlin файла на DiPlay (без тестовете), 88 720 реда, сравнени с C версията тук.
Генерирано от изходния код на DiPlay (github.com/shihabal3amri/DiPlay, commit от 2026-11-30).

| Състояние | Файлове |
|---|---|
| готово | 103 |
| частично | 47 |
| липсва | 187 |
| покрито от Linux | 130 |
| без хардуер | 9 |

**готово** — пренесено в C/приложението. **частично** — има го, но не всичко. **липсва** — трябва да се пренесе. **покрито от Linux** — съществува само заради Android/BYD рамката; на Linux същото го вършат ядрото, usbmuxd, libimobiledevice, root, apt. **без хардуер** — няма такова устройство на компютър.

## Какво липсва (по важност)

- `shared/media/MicrophoneCaptureCheck` — микрофон
- `shared/airplay/BufferedAudioStream` — основно буферирано аудио (stream 103, Apple Music)
- `shared/media/MediaClockTrim` — корекция на дрейфа на аудио часовника
- `shared/media/CarPlayPlaybackStatus` — NowPlaying (0x5001)
- `shared/transport/Iap2FileTransferReceiver` — обложка на песента (NowPlaying artwork)
- `common/CarPlayMediaKeys` — медийни клавиши
- `shared/airplay/CarPlayMediaButton` — медийни клавиши → HID (Linux: клавиатура/волан през evdev)
- `common/CarPlayNightMode` — нощен режим на CarPlay
- `shared/location/AndroidCarPlayLocationProvider` — GPS източник (gpsd/GeoClue на Linux)
- `shared/transport/Iap2LocationClient` — GPS към iPhone (NMEA)
- `shared/media/NavigationAudioGain` — заглушаване на навигацията
- `common/FpsCounterOverlay` — FPS върху CarPlay
- `common/CarPlayBlackCornerOverlay` — черни заоблени ъгли
- `common/CarPlayCallKeys` — клавиши за разговор
- `common/CarPlayPicture` — яркост/контраст
- `common/CarPlayPicturePanel` — яркост/контраст
- `common/CarPlayRemoteKeys` — клавиши
- `common/CarPlayRotation` — завъртане
- `common/CarPlayViewAreas` — view areas / safe area
- `common/CrashRecord` — запис при срив
- `common/HevcSupport` — HEVC видео
- `common/MediaKeyHold` — клавиши
- `common/PendingReconnect` — повторно свързване
- `common/SettingsReadiness` — проверка на готовността
- `common/WifiChannelScanner` — сканиране на канали
- `common/WirelessStartupRetryBudget` — повторни опити
- `common/backup/SettingsBackupCodec` — архив на настройките
- `common/backup/SettingsBackupServer` — архив на настройките
- `common/backup/SettingsQrCode` — архив на настройките
- `shared/BluetoothDiagnosticSnapshot` — 
- `shared/airplay/AudioPacketCapture` — диагностичен запис на аудио пакети
- `shared/airplay/CarPlayClusterDisplay` — втори екран (stream 111) за табло
- `shared/airplay/CarPlayDisplayScale` — мащаб 0.3–1.0 / custom %
- `shared/airplay/CarPlaySize` — размер на контролите (физически мм)
- `shared/airplay/CarPlayUiScale` — по-голямо платно за по-малки контроли
- `shared/airplay/FeedbackPositionMonitor` — проверка на позицията в /feedback
- `shared/airplay/RtpClockProbe` — диагностика на RTP часовника
- `shared/airplay/SafeArea` — безопасна зона / заоблени ъгли
- `shared/airplay/ScreenShape` — форма на екрана
- `shared/airplay/VideoInCar` — iOS 27 видео в колата
- `shared/airplay/VideoRequestAdmission` — iOS 27 видео в колата
- `shared/airplay/VideoResourceFile` — iOS 27 видео в колата
- `shared/airplay/VideoSettingsChannel` — iOS 27 видео в колата
- `shared/iap2/message/Iap2LaneGuidance` — навигация: ленти (0x5204)
- `shared/iap2/trace/Iap2FrameFormatter` — четим iAP2 trace
- `shared/media/AmbientAlbumPalette` — 
- `shared/media/AmbientLampSession` — 
- `shared/media/AmbientMusicActivityPolicy` — 
- `shared/media/AmbientMusicBandAnalyzer` — 
- `shared/media/AmbientMusicBassAnalyzer` — 
- `shared/media/AmbientMusicColorDetector` — 
- `shared/media/AmbientMusicController` — 
- `shared/media/AmbientMusicDynamics` — 
- `shared/media/AmbientMusicEnvelope` — 
- `shared/media/AmbientMusicSettings` — 
- `shared/media/AmbientPhonePlaybackState` — 
- `shared/media/EchoReference` — ехо при разговори
- `shared/media/MediaFailureSummary` — 
- `shared/media/MediaTrackStall` — засичане на спрял звук
- `shared/media/NavigationPlayback` — навигация
- `shared/media/SpeexEchoCanceller` — ехо при разговори (speexdsp)
- `shared/media/TouchLatencyProbe` — диагностика
- `shared/media/VoiceFilter` — филтър за глас
- `shared/mfi/MfiSelfCheck` — проверка на чипа
- `shared/mfi/RemoteMfiAuthenticationClient` — MFi през HTTP сървър
- `shared/network/AirPlayPortSelector` — резервен порт, ако 7000 е зает
- `shared/network/HotspotAddressRecovery` — повторно търсене на адрес
- `shared/network/TcpLiveness` — засичане на изчезнал iPhone
- `shared/network/WifiStationWatch` — смяна на Wi-Fi по време на USB
- `shared/network/WirelessReceiveDiagnostics` — диагностика
- `shared/network/WirelessStartupDiagnostics` — диагностика
- `shared/orchestration/CarPlayVideoListener` — iOS 27 видео
- `shared/orchestration/FirstTcpWatchdog` — watchdog
- `shared/orchestration/PhoneSyslogCapture` — syslog от iPhone (idevicesyslog)
- `shared/orchestration/WiredSessionMemory` — памет за USB порта
- `shared/orchestration/WiredStartAgain` — повторен старт по USB
- `shared/orchestration/WiredStartWatchdog` — watchdog
- `shared/orchestration/WirelessConnectionProof` — потвърждение на сесията
- `shared/shared/MyCarAppScreen` — 
- `shared/shared/MyCarAppService` — 
- `shared/shared/MyCarAppSession` — 
- `shared/transport/BluetoothAdapterProof` — памет за работещи адаптери
- `shared/transport/BluetoothLinkCheck` — проверка, че RFCOMM наистина носи данни
- `shared/transport/Ch341DeviceMatcher` — MFi чип през USB-I2C CH341
- `shared/transport/Ch341I2cStreamEncoder` — CH341
- `shared/transport/Ch341I2cTransport` — CH341
- `shared/transport/Ch341UsbHost` — CH341
- `shared/transport/Iap2VehicleStatus` — пробег/заряд на EV
- `shared/transport/NcmLinkStats` — броячи на NCM
- `shared/transport/NcmTrafficCounter` — броячи на NCM
- `shared/transport/VehicleSpeedNmea` — скорост към iPhone
- `TelecomPhoneAudioBackend` — разговори: звуков режим, бутони → PipeWire на Linux
- `VoipCallWatcher` — разговори: звуков режим, бутони → PipeWire на Linux
- `CallSpeaker` — разговори: звуков режим, бутони → PipeWire на Linux
- `BluetoothRadioRequest` — Bluetooth управление → BlueZ на Linux
- `BluetoothSuspendLease` — Bluetooth управление → BlueZ на Linux
- `BydAmapAdapter` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydBattery` — данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux
- `BydBluetoothSuspend` — Bluetooth управление → BlueZ на Linux
- `BydCallPopupGuard` — разговори: звуков режим, бутони → PipeWire на Linux
- `BydCarPlayCall` — разговори: звуков режим, бутони → PipeWire на Linux
- `BydClusterBridge` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydClusterFrame` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydClusterMapPause` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydClusterNaviMode` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydClusterSong` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydClusterSpeedReader` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydClusterVehicleReader` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydDiLink3ClusterOutput` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydFactoryNavigationOutput` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydFactoryTurnCode` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydHudArrival` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydHudBridge` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydHudPayload` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydHudProtocol` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydHudRouteState` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydManeuverCodes` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydNavigationOutputs` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydOemClusterHold` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydOemClusterNavi` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydParkedState` — данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux
- `BydStandaloneHudOutput` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `BydTyres` — данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux
- `BydVehicleCapabilityProbe` — данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux
- `BydVehicleFields` — данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux
- `BydWheelSpeed` — данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux
- `CarPlayCallKeyPolicy` — разговори: звуков режим, бутони → PipeWire на Linux
- `CarPlayCallWatchOwnership` — разговори: звуков режим, бутони → PipeWire на Linux
- `CarPlayCallWrites` — разговори: звуков режим, бутони → PipeWire на Linux
- `ClusterTurnGuidance` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `DiLink3ClusterModeSession` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `DiLink3ClusterRecoveryJournal` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `FceCarPropertyWriter` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `FceClusterBridge` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `FceClusterOutput` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `NavigationOutputLog` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `NavigationOutputWorker` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `OemClusterHoldSession` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `RouteGuidanceTally` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `CarPlayGlance` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `CarPlayMediaButton` — медийни клавиши → HID (Linux: клавиатура/волан през evdev)
- `ClusterBackgroundSettings` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterPlayerSettings` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterSpeedometerArtworkSettings` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterSpeedometerOverlay` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterTurnCardOverlay` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `StandaloneHudDemoActivity` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `StandaloneHudPackets` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `AdbClusterActivity` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `AdbClusterRouter` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `CenterMapOverlay` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterActivityState` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterArtworkBackground` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterCardPlacementPreview` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterDashboardView` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterLaunchGate` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterMapPresentation` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterMusicSettings` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterMusicState` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterMusicView` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterOutputVisibility` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterPlayerView` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterProjectionWatchdog` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterSafeAreaPreviewFrame` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterSpeedometerView` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterTurnCardView` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `ClusterVideoTexture` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `DiLink4ClusterDisplay` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `DiLink51ClusterLayout` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `DiLink51ClusterMonitor` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `EcarxWheelSpeed` — данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux
- `GeelyClusterDisplay` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `GeelyClusterProjection` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `GeelyWheelKeyCodes` — бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер)
- `GeelyWheelKeys` — бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер)
- `LauncherBubble` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `LauncherBubbleLayout` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `LegacyClusterLayout` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `MapEmbedService` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `MapMirrors` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `NavigationWheelKeyPolicy` — бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер)
- `NavigationWidget` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `WheelKeyLog` — бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер)
- `WheelKeyService` — бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер)
- `WheelKeyServiceReset` — бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер)
- `WheelKeyServiceState` — бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер)
- `DiLinkGeneration` — табло/HUD/навигационни картички → втори монитор или прозорец на Linux
- `SettingsBackupCodec` — архив на настройките
- `SettingsBackupServer` — архив на настройките
- `SettingsQrCode` — архив на настройките

## Всички файлове

### shared (1)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| BluetoothDiagnosticSnapshot | 115 | липсва |  |

### shared/transport (46)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| BlockingDuplexByteStream | 18 | готово | fd четене/писане |
| BluetoothAdapterProof | 69 | липсва | памет за работещи адаптери |
| BluetoothLinkCheck | 130 | липсва | проверка, че RFCOMM наистина носи данни |
| BluetoothRadioCheck | 49 | частично | src/bt.c |
| BluetoothRfcommDuplexStream | 363 | готово | src/bt.c |
| Ch341DeviceMatcher | 15 | липсва | MFi чип през USB-I2C CH341 |
| Ch341I2cStreamEncoder | 182 | липсва | CH341 |
| Ch341I2cTransport | 234 | липсва | CH341 |
| Ch341UsbHost | 345 | липсва | CH341 |
| EthernetIpv6Codec | 159 | покрито от Linux | ядрото (cdc_ncm) |
| I2cTransport | 29 | готово | src/mfi.c |
| Iap2ControlDeadline | 24 | частично | src/iap2.c таймаути |
| Iap2CsmChannel | 246 | готово | src/iap2.c |
| Iap2FileTransferReceiver | 140 | липсва | обложка на песента (NowPlaying artwork) |
| Iap2IdentificationClient | 455 | готово | src/iap2.c |
| Iap2LinkChannel | 404 | готово | src/iap2.c |
| Iap2LinkEngine | 743 | готово | src/iap2.c |
| Iap2LocationClient | 237 | липсва | GPS към iPhone (NMEA) |
| Iap2RxLog | 27 | частично | логове |
| Iap2UsbMuxHost | 592 | покрито от Linux | usbmuxd + libimobiledevice го правят |
| Iap2VehicleStatus | 131 | липсва | пробег/заряд на EV |
| Iap2WiredControlClient | 262 | готово | src/iap2.c + usb.c |
| Iap2WirelessControlClient | 415 | готово | src/iap2.c (без accessoryPointBssid) |
| IphoneCarPlayConfiguration | 95 | готово | src/usb.c usb_carplay_config |
| IphoneUsbAdbGrant | 196 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| IphoneUsbHost | 621 | готово | src/usb.c (sysfs) |
| LinuxI2cTransport | 145 | готово | src/mfi.c i2c:/dev/i2c-N |
| LockdownCarKitClient | 143 | готово | src/usb.c (libimobiledevice) |
| LockdownPairRecord | 433 | покрито от Linux | libimobiledevice/usbmuxd |
| LockdownPairingClient | 283 | покрито от Linux | libimobiledevice |
| LockdownPlistChannel | 331 | покрито от Linux | libimobiledevice |
| LockdownTlsEngineFactory | 104 | покрито от Linux | libimobiledevice |
| NcmFunctionDiscovery | 66 | готово | src/usb.c |
| NcmLinkStats | 124 | липсва | броячи на NCM |
| NcmTrafficCounter | 177 | липсва | броячи на NCM |
| NcmUsbBridge | 637 | покрито от Linux | ядрото (cdc_ncm) |
| Ntb16Codec | 121 | покрито от Linux | ядрото (cdc_ncm) |
| TlsDuplexChannel | 437 | покрито от Linux | libimobiledevice |
| UsbConfigurationSelection | 54 | готово | src/usb.c |
| UsbMuxFrameBuffer | 135 | покрито от Linux | usbmuxd |
| UsbNeighborDiscovery | 59 | покрито от Linux | ядрото |
| UsbPermissionActivityProbe | 48 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| UsbPermissionBroadcast | 24 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| UsbReadQueuePolicy | 87 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| UsbRequestQueue | 127 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| VehicleSpeedNmea | 122 | липсва | скорост към iPhone |

### shared/telecom (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| PhoneAudioRoute | 232 | частично | звук при разговор |
| TelecomPhoneAudioBackend | 159 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |
| VoipCallWatcher | 70 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |

### shared/shared (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| MyCarAppScreen | 16 | липсва |  |
| MyCarAppService | 14 | липсва |  |
| MyCarAppSession | 10 | липсва |  |

### shared/orchestration (18)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| CarPlayController | 3735 | частично | src/main.c + usb.c + bt.c: без повторни опити и watchdog-ове |
| CarPlayRuntimeConfig | 175 | частично | main.c опции |
| CarPlayVideoListener | 102 | липсва | iOS 27 видео |
| ConnectionDiagnosticLines | 97 | частично | логове/диагностика |
| ConnectionFailureCause | 16 | частично | логове |
| ConnectionIoDiagnostics | 75 | частично | логове/диагностика |
| DashboardMapEligibility | 10 | частично | логове/диагностика |
| FirstTcpWatchdog | 67 | липсва | watchdog |
| ManualHotspotProvisioning | 26 | готово | diplay-helper DiPlay-XXXX |
| ManualHotspotValidation | 33 | частично | diplay-helper |
| MfiRuntime | 41 | частично | mfi.c |
| PhoneSyslogCapture | 54 | липсва | syslog от iPhone (idevicesyslog) |
| WiredConfigurationAction | 46 | частично | логове/диагностика |
| WiredSessionMemory | 23 | липсва | памет за USB порта |
| WiredStartAgain | 34 | липсва | повторен старт по USB |
| WiredStartWatchdog | 88 | липсва | watchdog |
| WirelessAirPlayHandshake | 78 | частично | airplay.c |
| WirelessConnectionProof | 128 | липсва | потвърждение на сесията |

### shared/network (52)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AirPlayPortSelector | 216 | липсва | резервен порт, ако 7000 е зает |
| CarHotspotAdbFallback | 133 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| CarHotspotConfigRead | 151 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| CarHotspotConfigWrite | 218 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| CarHotspotSettings | 59 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| CarHotspotStartMain | 298 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| CarHotspotStatus | 43 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| CarHotspotTethering | 203 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| CarPlayBonjour | 680 | частично | src/mdns.c: обявяване; намирането непроверено |
| CarPlayVpnService | 459 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| ExistingWifiManager | 241 | готово | src/wifi.c (-a) |
| GeelyHeadUnit | 35 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| HotspotAddressPolicy | 70 | частично | main.c |
| HotspotAddressRecovery | 63 | липсва | повторно търсене на адрес |
| HotspotInterfaceBssid | 68 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinCapability | 98 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinElement | 18 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinFirmware | 39 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinJournal | 82 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinLock | 14 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinPlatform | 93 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinRepair | 85 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinRepairMain | 81 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| HotspotJoinTransaction | 113 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| Ipv6NcmBridge | 284 | покрито от Linux | ядрото |
| LegacyHotspotRadio | 51 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| LocalOnlyHotspotInterfacePolicy | 24 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| LocalOnlyHotspotManager | 833 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| LocalOnlyHotspotRadioInfo | 124 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| ManualHotspotInterfaces | 204 | готово | diplay-helper |
| ManualHotspotManager | 411 | готово | packaging/diplay-helper (вградена точка) |
| ManualHotspotReadiness | 114 | готово | diplay-helper |
| P2pConfigBuildDiagnostics | 79 | готово | логове в /run/diplay/diplay.log |
| P2pConfigurationMemory | 37 | готово | /var/lib/diplay/p2p.json |
| P2pOwnership | 20 | готово | diplay-helper DIRECT-dp<12 hex>-XXXX |
| P2pStartupRecovery | 188 | частично | diplay-helper: опитва следващ канал; без повторен опит след срив |
| PlatformTetheringStart | 163 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| TcpLiveness | 119 | липсва | засичане на изчезнал iPhone |
| WifiChannelRanker | 62 | готово | diplay-helper quietest_24_channel |
| WifiDirectSupport | 34 | готово | diplay-helper p2p_device |
| WifiP2pChannels | 55 | готово | diplay-helper --channel + diplay-app |
| WifiP2pGroupManager | 971 | готово | packaging/diplay-helper p2p_up (wpa_supplicant P2P GO, legacy WPA2) |
| WifiP2pLegacyChannels | 84 | готово | diplay-helper (5 GHz, после 2.4 GHz) |
| WifiScanPause | 183 | частично | diplay-helper scan_pause: изключва фоновото търсене (bgscan) на свързаната мрежа, докато върви CarPlay; без домашна мрежа NetworkManager още търси |
| WifiScanPauseMain | 148 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| WifiScanPauseSession | 89 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| WifiStationWatch | 155 | липсва | смяна на Wi-Fi по време на USB |
| WirelessHostAddress | 29 | частично | main.c: само IPv4 |
| WirelessHotspotManager | 115 | готово | diplay-helper + main.c |
| WirelessReceiveDiagnostics | 125 | липсва | диагностика |
| WirelessStartupDiagnostics | 130 | липсва | диагностика |
| WirelessStartupPolicy | 40 | частично | таймаути |

### shared/mfi (7)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Iap2MfiAuthenticationClient | 119 | готово | src/iap2.c + mfi.c |
| LocalMfiAuthenticationClient | 105 | готово | src/mfi.c local: |
| LocalMfiProbe | 41 | покрито от Linux | Android ADB проба (на Linux не е нужно) |
| MfiAuthenticationClient | 263 | готово | src/mfi.c |
| MfiDeviceScanner | 155 | частично | src/mfi.c: един адрес |
| MfiSelfCheck | 55 | липсва | проверка на чипа |
| RemoteMfiAuthenticationClient | 386 | липсва | MFi през HTTP сървър |

### shared/media (50)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AmbientAlbumPalette | 104 | липсва |  |
| AmbientLampSession | 187 | липсва |  |
| AmbientMusicActivityPolicy | 48 | липсва |  |
| AmbientMusicBandAnalyzer | 90 | липсва |  |
| AmbientMusicBassAnalyzer | 35 | липсва |  |
| AmbientMusicColorDetector | 138 | липсва |  |
| AmbientMusicController | 314 | липсва |  |
| AmbientMusicDynamics | 44 | липсва |  |
| AmbientMusicEnvelope | 100 | липсва |  |
| AmbientMusicSettings | 52 | липсва |  |
| AmbientPhonePlaybackState | 28 | липсва |  |
| AndroidMediaSink | 3102 | частично | src/video.c + audio.c (ALSA, fbdev); декодиране на GPU през VA-API като MediaCodec, иначе на CPU |
| AudioBufferProgress | 22 | покрито от Linux | AudioTrack (на Linux не е нужно) |
| AudioChannelMapping | 101 | частично | src/audio.c: един ALSA изход |
| CallSpeaker | 35 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |
| CarPlayPlaybackStatus | 109 | липсва | NowPlaying (0x5001) |
| CarPlayTouchMapper | 34 | готово | src/touch.c |
| CarPlayVideoLayout | 19 | частично | src/video.c: разтяга без запазване на пропорциите |
| EchoReference | 125 | липсва | ехо при разговори |
| FramePacer | 59 | готово | src/pacer.c |
| LegacyAudioFallback | 39 | покрито от Linux | Android (на Linux не е нужно) |
| LiveVideoMeter | 43 | частично | stats |
| LostMusicFill | 86 | готово | src/audio.c |
| MediaAudioBuffer | 75 | готово | src/audio.c |
| MediaClockTrim | 239 | липсва | корекция на дрейфа на аудио часовника |
| MediaCodecStartup | 22 | покрито от Linux | Android MediaCodec (на Linux не е нужно) |
| MediaCodecSupport | 198 | готово | src/airplay.c/video.c (libavcodec) |
| MediaFailureSummary | 29 | липсва |  |
| MediaPacketLagGuard | 65 | готово | src/audio.c |
| MediaTrackStall | 220 | липсва | засичане на спрял звук |
| MicrophoneCaptureCheck | 96 | липсва | микрофон |
| MicrophoneCaptureStats | 242 | частично | src/mic.c mic stats |
| MicrophoneOpusEncoder | 34 | готово | src/mic.c (libopus през libavcodec) |
| MicrophoneUplink | 965 | частично | src/mic.c: ALSA запис, PCM/Opus, RTP; без ехо-канцелиране |
| MtkDecoderTuning | 90 | покрито от Linux | MediaTek (на Linux не е нужно) |
| NavigationAudioGain | 30 | липсва | заглушаване на навигацията |
| NavigationPlayback | 47 | липсва | навигация |
| NavigationPromptFocus | 125 | покрито от Linux | Android audio focus (на Linux не е нужно) |
| OpusEncoder | 142 | готово | src/mic.c (libopus) |
| OpusEncoderSupport | 38 | готово | src/mic.c mic_opus_available |
| PacingDelay | 57 | готово | src/pacer.c |
| PcmUpsampler | 125 | частично | libswresample |
| SoftwareOpusEncoder | 72 | покрито от Linux | Java Opus; на Linux libopus |
| SpeexEchoCanceller | 71 | липсва | ехо при разговори (speexdsp) |
| TouchLatencyProbe | 20 | липсва | диагностика |
| VideoBacklogRecovery | 64 | готово | src/video.c |
| VideoDecodeQueue | 121 | готово | src/video.c |
| VideoStats | 128 | готово | src/video.c stats |
| VideoSurfaceHandoff | 63 | покрито от Linux | Android Surface (на Linux не е нужно) |
| VoiceFilter | 61 | липсва | филтър за глас |

### shared/location (1)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AndroidCarPlayLocationProvider | 146 | липсва | GPS източник (gpsd/GeoClue на Linux) |

### shared/iap2/wire (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Iap2CsmFramer | 174 | готово | src/iap2.c |
| Iap2Wire | 151 | готово | src/iap2.c |
| Iap2WireCodec | 159 | готово | src/iap2.c |

### shared/iap2/trace (1)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Iap2FrameFormatter | 220 | липсва | четим iAP2 trace |

### shared/iap2/session (1)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Iap2Session | 149 | готово | src/iap2.c |

### shared/iap2/message (2)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Iap2LaneGuidance | 56 | липсва | навигация: ленти (0x5204) |
| Iap2Messages | 321 | частично | src/iap2.c: само нужните съобщения |

### shared/iap2/catalog (1)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Iap2Endpoint | 938 | частично | каталог: само ползваните полета |

### shared/iap2/body (2)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Iap2BodyBuilder | 174 | готово | src/iap2.c p_* |
| Iap2BodyReader | 196 | готово | src/iap2.c |

### shared/hud (61)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AmbientWorkerOwnerLock | 42 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| BluetoothRadioRequest | 47 | липсва | Bluetooth управление → BlueZ на Linux |
| BluetoothSuspendLease | 201 | липсва | Bluetooth управление → BlueZ на Linux |
| Byd13CatalogProbeMain | 86 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| BydAdbAccess | 58 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| BydAdbShell | 71 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| BydAmapAdapter | 114 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydAmbientLampHold | 51 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| BydAmbientLightClient | 273 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| BydAmbientLightPolicy | 60 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| BydAmbientLightWorker | 342 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| BydBattery | 234 | липсва | данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux |
| BydBluetoothSuspend | 246 | липсва | Bluetooth управление → BlueZ на Linux |
| BydBootStartRepair | 50 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| BydCallPopupGuard | 193 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |
| BydCarMusicRhythm | 363 | покрито от Linux | BYD/Geely автомобилни услуги (Android) (на Linux не е нужно) |
| BydCarPlayCall | 557 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |
| BydClusterBridge | 234 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydClusterFrame | 57 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydClusterMapPause | 80 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydClusterNaviMode | 29 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydClusterSong | 504 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydClusterSpeedReader | 36 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydClusterVehicleReader | 77 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydDiLink3ClusterOutput | 119 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydFactoryNavigationOutput | 65 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydFactoryTurnCode | 14 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydHudArrival | 111 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydHudBridge | 322 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydHudPayload | 73 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydHudProtocol | 19 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydHudRouteState | 265 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydManeuverCodes | 68 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydNavigationOutputs | 198 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydOemClusterHold | 26 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydOemClusterNavi | 91 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydOutputSettings | 250 | покрито от Linux | BYD/Geely автомобилни услуги (Android) (на Linux не е нужно) |
| BydParkedState | 44 | липсва | данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux |
| BydStandaloneHudOutput | 87 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| BydStandaloneNavigationBridge | 85 | покрито от Linux | BYD/Geely автомобилни услуги (Android) (на Linux не е нужно) |
| BydStandalonePackets | 82 | покрито от Linux | BYD/Geely автомобилни услуги (Android) (на Linux не е нужно) |
| BydStandaloneSession | 68 | покрито от Linux | BYD/Geely автомобилни услуги (Android) (на Linux не е нужно) |
| BydStarterBridge | 120 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| BydTyres | 95 | липсва | данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux |
| BydVehicleCapabilityProbe | 159 | липсва | данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux |
| BydVehicleFields | 208 | липсва | данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux |
| BydWheelSpeed | 159 | липсва | данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux |
| CarMusicLinkDrop | 468 | покрито от Linux | BYD/Geely автомобилни услуги (Android) (на Linux не е нужно) |
| CarPlayCallKeyPolicy | 59 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |
| CarPlayCallWatchOwnership | 163 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |
| CarPlayCallWrites | 38 | липсва | разговори: звуков режим, бутони → PipeWire на Linux |
| ClusterTurnGuidance | 19 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| DiLink3ClusterModeSession | 106 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| DiLink3ClusterRecoveryJournal | 16 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| FceCarPropertyWriter | 71 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| FceClusterBridge | 92 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| FceClusterOutput | 234 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| NavigationOutputLog | 133 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| NavigationOutputWorker | 36 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| OemClusterHoldSession | 47 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| RouteGuidanceTally | 47 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |

### shared/glance (1)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| CarPlayGlance | 123 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |

### shared/compat (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AudioFocusRequestCompat | 61 | покрито от Linux | Android API съвместимост (на Linux не е нужно) |
| Base64Compat | 100 | покрито от Linux | Android API съвместимост (на Linux не е нужно) |
| PlatformCompat | 18 | покрито от Linux | Android API съвместимост (на Linux не е нужно) |

### shared/airplay (54)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AirPlayConfig | 134 | частично | src/airplay.c ap_config: без insets |
| AirPlayControlDiagnostics | 11 | частично | логове |
| AirPlayCrypto | 226 | готово | src/crypto.c |
| AirPlayDisplaySettings | 93 | частично | -W/-H/-f; без стъпките на DiPlay |
| AirPlayHid | 154 | готово | src/touch.c + airplay.c HID |
| AirPlayIapTunnelStream | 174 | готово | src/airplay.c поток 130 |
| AirPlayIdentity | 19 | готово | src/main.c identity_load |
| AirPlayInfoPlist | 291 | частично | src/airplay.c /info: без вход за микрофон, без night mode, без cluster екран |
| AirPlayPeerDiagnostics | 17 | частично | логове |
| AirPlaySession | 1183 | частично | src/airplay.c: SETUP/TEARDOWN/команди; липсват buffered audio, alt screen, video-in-car, микрофон |
| AirPlayTcpAccepted | 37 | готово | src/airplay.c accept |
| AirPlayTouchSlots | 35 | частично | src/touch.c: слотове по пръст, непроверено с iPhone |
| AudioPacketCapture | 136 | липсва | диагностичен запис на аудио пакети |
| AudioStream | 262 | готово | src/airplay.c + audio.c (AAC/Opus/PCM) |
| BplistCodec | 399 | готово | src/bplist.c |
| BufferedAudioStream | 457 | липсва | основно буферирано аудио (stream 103, Apple Music) |
| Bytes | 24 | готово | src/util.h |
| CarPlayClusterDisplay | 137 | липсва | втори екран (stream 111) за табло |
| CarPlayDisplayScale | 48 | липсва | мащаб 0.3–1.0 / custom % |
| CarPlayMediaButton | 159 | липсва | медийни клавиши → HID (Linux: клавиатура/волан през evdev) |
| CarPlayMediaEngine | 770 | частично | src/airplay.c + audio.c: миксер без duck/attenuation |
| CarPlaySize | 19 | липсва | размер на контролите (физически мм) |
| CarPlayUiScale | 39 | липсва | по-голямо платно за по-малки контроли |
| ClusterBackgroundSettings | 19 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterPlayerSettings | 30 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterSpeedometerArtworkSettings | 18 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterSpeedometerOverlay | 61 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterTurnCardOverlay | 63 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ControlBodyBudget | 47 | частично | src/airplay.c: фиксиран лимит 4 MB, без общ бюджет |
| ControlCipher | 55 | готово | src/airplay.c + crypto.c |
| ControlFrameBuffer | 63 | готово | src/airplay.c |
| ControlMessageReader | 117 | готово | src/airplay.c |
| FeedbackPositionMonitor | 52 | липсва | проверка на позицията в /feedback |
| IapTunnel | 225 | готово | src/airplay.c |
| MfiSapAuthSetup | 183 | готово | src/mfi.c + airplay.c /auth-setup |
| MicrophonePacketizer | 160 | готово | src/mic.c send_packet |
| MicrophoneStart | 52 | готово | src/airplay.c (500 ms без звук, разговорите чакат) |
| NtpClock | 240 | готово | src/airplay.c |
| PairSetup | 137 | готово | src/pairing.c |
| PairVerify | 127 | готово | src/pairing.c |
| PairingStore | 16 | готово | src/pairing.c (state_dir) |
| RtpClockProbe | 42 | липсва | диагностика на RTP часовника |
| RtspMessage | 162 | готово | src/airplay.c |
| SafeArea | 172 | липсва | безопасна зона / заоблени ъгли |
| ScreenShape | 108 | липсва | форма на екрана |
| ScreenStream | 294 | готово | src/airplay.c + video.c |
| Srp6a | 110 | готово | src/pairing.c |
| StreamEndDiagnostics | 68 | частично | логове при край на поток |
| StreamReceiveStats | 126 | частично | video/audio stats редове |
| Tlv8Codec | 78 | готово | src/tlv8.c |
| VideoInCar | 257 | липсва | iOS 27 видео в колата |
| VideoRequestAdmission | 120 | липсва | iOS 27 видео в колата |
| VideoResourceFile | 90 | липсва | iOS 27 видео в колата |
| VideoSettingsChannel | 121 | липсва | iOS 27 видео в колата |

### shared/adb (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AdbKeys | 85 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| AdbPacket | 61 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| LocalAdb | 284 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |

### samples/maphost/src/main/java/com/diplay/maphost (1)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| MainActivity | 205 | покрито от Linux | примерни Android приложения (на Linux не е нужно) |

### samples/home/src/main/java/com/diplay/home (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| DiPlayMapPanel | 187 | покрито от Linux | примерни Android приложения (на Linux не е нужно) |
| HomeActivity | 278 | покрито от Linux | примерни Android приложения (на Linux не е нужно) |
| WidgetBoard | 191 | покрито от Linux | примерни Android приложения (на Linux не е нужно) |

### mobile/src/debug/java/com/shilapi/xcertplay/hud (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| StandaloneHudDemoActivity | 147 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| StandaloneHudPackets | 19 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| StarterBridgeReceiver | 18 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |

### common (134)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| AdbClusterActivity | 368 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| AdbClusterRouter | 185 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| AirPlayIconSizing | 34 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| AirPlayPersistence | 1778 | готово | diplay-app settings.json |
| AlbumTrackIdentity | 15 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| AmbientBehaviorText | 49 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| AmbientLightThreshold | 19 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| AmbientSwatchGrid | 150 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| AndroidAmbientLight | 53 | без хардуер | лампи за осветление на BYD: няма такъв хардуер на компютър |
| AndroidScreenShape | 67 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| AndroidTvInputMode | 32 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| AppAppearance | 107 | готово | diplay-app |
| AppDialogs | 59 | готово | diplay-app |
| AppLocale | 174 | готово | diplay-app (en/bg) |
| AsyncDiagnosticLog | 28 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| AudioChannelPreview | 129 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| BootReceiver | 43 | готово | diplay-app autostart |
| BoundedDiagnosticWriter | 76 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| BydVehicleSettingsBackend | 36 | покрито от Linux | табло/волан/осветление на конкретни коли (Android) (на Linux не е нужно) |
| CarBluetoothAudioProbe | 78 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| CarBrandBadge | 34 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| CarButtonImagePicker | 37 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| CarHotspotSetup | 56 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| CarPlayBlackCornerOverlay | 79 | липсва | черни заоблени ъгли |
| CarPlayCallKeys | 97 | липсва | клавиши за разговор |
| CarPlayDock | 30 | частично | -r десен волан |
| CarPlayHostActivity | 7372 | частично | src/video.c fbdev конзола |
| CarPlayMediaKeys | 685 | липсва | медийни клавиши |
| CarPlayNightMode | 186 | липсва | нощен режим на CarPlay |
| CarPlayPicture | 87 | липсва | яркост/контраст |
| CarPlayPicturePanel | 129 | липсва | яркост/контраст |
| CarPlayRemoteKeys | 154 | липсва | клавиши |
| CarPlayRotation | 135 | липсва | завъртане |
| CarPlayScreen | 85 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| CarPlayVideo | 549 | частично | src/video.c |
| CarPlayVideoActivity | 400 | покрито от Linux | Android (на Linux не е нужно) |
| CarPlayVideoSurface | 110 | покрито от Linux | Android (на Linux не е нужно) |
| CarPlayViewAreas | 266 | липсва | view areas / safe area |
| CenterMapOverlay | 274 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterActivityState | 65 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterArtworkBackground | 157 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterCardPlacementPreview | 74 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterDashboardView | 45 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterLaunchGate | 42 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterMapPresentation | 344 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterMusicSettings | 32 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterMusicState | 43 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterMusicView | 232 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterOutputVisibility | 15 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterPlayerView | 337 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterProjectionWatchdog | 77 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterSafeAreaPreviewFrame | 25 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterSpeedometerView | 398 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterTurnCardView | 280 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ClusterVideoTexture | 41 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| ConnectionFailureGuidance | 93 | частично | diplay-app съобщения |
| CrashRecord | 98 | липсва | запис при срив |
| DarkMode | 14 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| DiLink4ClusterDisplay | 48 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| DiLink51ClusterLayout | 116 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| DiLink51ClusterMonitor | 85 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| DiPlayActivity | 7734 | частично | packaging/diplay-app |
| DiPlayBluetooth | 17 | готово | diplay-app |
| DiPlayBootstrap | 92 | покрито от Linux | Android (на Linux не е нужно) |
| DiPlayButton | 94 | готово | diplay-app |
| DiPlayPalette | 98 | готово | packaging/diplay-app |
| DiPlaySessionService | 67 | покрито от Linux | Android услуга (на Linux не е нужно) |
| DiagnosticExportStore | 173 | готово | diplay-app отчет |
| DiagnosticRedactor | 25 | частично | helper скрива паролата |
| DiagnosticReportProvider | 6 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| DiagnosticSettingsReport | 31 | готово | diplay-app |
| DisplayDiagnosticSnapshot | 58 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| EcarxWheelSpeed | 251 | липсва | данни от колата (скорост, батерия, гуми) → OBD-II/CAN адаптер на Linux |
| FpsCounterOverlay | 87 | липсва | FPS върху CarPlay |
| GeelyClusterDisplay | 90 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| GeelyClusterProjection | 159 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| GeelyWheelKeyCodes | 28 | липсва | бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер) |
| GeelyWheelKeys | 150 | липсва | бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер) |
| HarmanFullscreenCompat | 24 | покрито от Linux | Android/ADB специфика; на Linux root и systemd |
| HevcSupport | 26 | липсва | HEVC видео |
| HomeCardTransport | 6 | готово | diplay-app |
| HomeScreenMonitor | 156 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| HotspotJoinControls | 116 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| ImageCropActivity | 406 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| InitialAlbumRecovery | 102 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| InterfaceSize | 127 | покрито от Linux | Android (на Linux не е нужно) |
| IphoneCornerMask | 56 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| IphoneResolvingDataSource | 199 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| IphoneVideoPlaybackPolicy | 67 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| LastConnectionProblem | 191 | готово | diplay-app |
| LauncherBubble | 418 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| LauncherBubbleLayout | 84 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| LegacyClusterLayout | 22 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| LocalizedOptions | 66 | готово | diplay-app |
| MainActivity | 142 | покрито от Linux | Android (на Linux не е нужно) |
| MapEmbedService | 262 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| MapMirrors | 85 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| MediaKeyHold | 174 | липсва | клавиши |
| MusicOutputDiagnostics | 48 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| NavigationWheelKeyPolicy | 43 | липсва | бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер) |
| NavigationWheelSettings | 19 | готово | diplay-app |
| NavigationWidget | 135 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| NowPlayingArtworkQueue | 104 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| OwnScreenStart | 37 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| PendingReconnect | 18 | липсва | повторно свързване |
| PhoneBluetoothReceiver | 86 | готово | diplay-app: свързване при Bluetooth |
| ProcessExitDiagnostics | 78 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| SafeAreaEditorView | 208 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| SameTaskCarPlayHostActivity | 8 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| SessionLogFile | 102 | готово | /run/diplay/diplay.log |
| SettingsLayoutPolicy | 25 | готово | diplay-app |
| SettingsLayoutPreferences | 20 | готово | diplay-app |
| SettingsReadiness | 20 | липсва | проверка на готовността |
| SidePanel | 45 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| StartupDiagnosticSnapshot | 41 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| StartupPhonePicker | 96 | готово | diplay-app Ask which iPhone |
| SystemBarSettings | 14 | готово | diplay-app |
| ThemeModeDiagnostics | 53 | готово | diplay-app |
| UsbAutoConfirmService | 162 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| UsbChargingCurrent | 20 | готово | diplay -c |
| UsbPermissionSetup | 132 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| VideoDiagnostics | 118 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| VideoLoadDiagnostics | 74 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| VpnPreConsent | 28 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| WaitingScreenColors | 10 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| WheelKeyLog | 149 | липсва | бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер) |
| WheelKeyService | 1180 | липсва | бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер) |
| WheelKeyServiceReset | 374 | липсва | бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер) |
| WheelKeyServiceState | 73 | липсва | бутони на волана → Linux evdev (клавиатура, USB/Bluetooth дистанционно, CAN адаптер) |
| WifiChannelScanner | 166 | липсва | сканиране на канали |
| WiredPermissions | 16 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| WiredTeardownGuard | 17 | покрито от Linux | Android UI/диагностика (на Linux не е нужно) |
| WirelessPermissions | 53 | покрито от Linux | Android рамка; на Linux: diplay-helper, ядрото, root |
| WirelessStartupRetryBudget | 31 | липсва | повторни опити |

### common/update (10)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| BackgroundUpdateWorker | 96 | покрито от Linux | Linux: apt/.deb |
| InternetNetworkSelector | 28 | покрито от Linux | Linux: apt/.deb |
| UpdateApkExport | 77 | покрито от Linux | Linux: apt/.deb |
| UpdateApkProvider | 6 | покрито от Linux | Linux: apt/.deb |
| UpdateAvailability | 93 | покрито от Linux | Linux: apt/.deb |
| UpdateCatalog | 52 | покрито от Linux | Linux: apt/.deb |
| UpdateChecksums | 37 | покрито от Linux | Linux: apt/.deb |
| UpdateClient | 98 | покрито от Linux | Linux: apt/.deb |
| UpdateReleaseLookup | 21 | покрито от Linux | Linux: apt/.deb |
| UpdateVersion | 22 | покрито от Linux | Linux: apt/.deb |

### common/ui/theme (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| Color | 10 | готово | diplay-app |
| Theme | 46 | готово | diplay-app |
| Type | 33 | готово | diplay-app |

### common/setup (2)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| DiLinkGeneration | 76 | липсва | табло/HUD/навигационни картички → втори монитор или прозорец на Linux |
| SetupGuide | 72 | частично | Connection setup страница |

### common/settings (4)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| ConnectionSettingsSection | 67 | готово | diplay-app |
| DisplaySettingsSection | 64 | готово | diplay-app |
| SettingsTheme | 51 | готово | diplay-app |
| SettingsWidgets | 358 | готово | diplay-app |

### common/backup (3)

| Файл | Редове | Състояние | Къде / защо |
|---|---:|---|---|
| SettingsBackupCodec | 256 | липсва | архив на настройките |
| SettingsBackupServer | 366 | липсва | архив на настройките |
| SettingsQrCode | 43 | липсва | архив на настройките |


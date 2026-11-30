# DiPlay за Linux

Linux порт на [DiPlay](https://github.com/shihabal3amri/DiPlay) (CarPlay приемник за Android коли), насочен към
Bonroad 7" Linux медия (платка SY-9010-V2.2, Audi A4 B7). Код на C, без JVM — устройството има ~128 MB RAM
и 16 MB флаш.

## Състояние

| Част | DiPlay (Kotlin) | Тук | Състояние |
|---|---|---|---|
| Плавно видео: часовник на iPhone → локален, самонастройващо се закъснение | `FramePacer`, `PacingDelay` | `src/pacer.c`, `src/video.c` | готово, тествано във VM |
| Без изпускане на референтни кадри, при задръстване → ключов кадър | `VideoBacklogRecovery` | `src/video.c` | готово |
| Буфер за всеки звуков поток, тишина за загубени пакети, ограничено закъснение | `MediaAudioBuffer`, `LostMusicFill`, `MediaPacketLagGuard` | `src/audio.c` | готово |
| Миксер: музика + навигация + Siri в един ALSA изход | (Android го прави сам) | `src/audio.c` | готово, без заглушаване (duck) на музиката |
| AirPlay управляващ канал (RTSP), bplist, TLV8 | `RtspMessage`, `BplistCodec`, `Tlv8Codec` | `src/airplay.c`, `src/bplist.c`, `src/tlv8.c` | готово, тествано |
| Сдвояване: pair-setup (SRP-6a), pair-verify, криптиране | `PairSetup`, `PairVerify`, `Srp6a`, `ControlCipher` | `src/pairing.c`, `src/crypto.c` | готово, тествано |
| MFi `/auth-setup`: чип по I2C или локален P-256 сертификат | `mfi/`, `MfiSapAuthSetup` | `src/mfi.c` | готово (I2C не е тестван без чип) |
| `/info`, SETUP, видео поток, AAC/Opus/PCM звук, NTP, `/feedback`, канал за събития | `AirPlaySession`, `CarPlayMediaEngine`, `ScreenStream`, `AudioStream`, `NtpClock` | `src/airplay.c` | готово, тествано |
| Тъч към iPhone (HID) | `AirPlayHid` | `src/touch.c`, `src/airplay.c` | готово, без тест с iPhone |
| Корекция на дрейфа на аудио часовника (PI) | `MediaClockTrim` | — | не е направено |
| iAP2 link слой, идентификация, MFi, абонаменти | `Iap2LinkEngine`, `Iap2IdentificationClient`, `Iap2MfiAuthenticationClient` | `src/iap2.c` | готово, тествано |
| Безжична настройка: Wi-Fi данни (0x5703), старт на сесия (0x4301) | `Iap2WirelessControlClient` | `src/iap2.c` | готово, тествано |
| iAP2 тунел вътре в AirPlay (поток 130) | `IapTunnel`, `AirPlayIapTunnelStream` | `src/airplay.c` | готово, тествано |
| Bluetooth RFCOMM към iPhone (BlueZ) | `BluetoothRfcommDuplexStream` | `src/bt.c` | написано, без тест (VM няма Bluetooth) |
| Bonjour: обявяване `_airplay._tcp`, намиране на iPhone, `/ctrl-int/1/connect` | `CarPlayBonjour` | `src/mdns.c` | обявяването работи; намирането не е тествано |
| Wi-Fi точка за достъп (AIC8800DL) | `WirelessHotspotManager` | `scripts/hotspot.sh` | скрипт с hostapd, без тест |
| Кабел USB (NCM) | `transport/` | `src/usb.c` | готово, без тест с iPhone (тригерът иска истинско устройство) |

## Програмата

```sh
make                 # diplay, replay, fake_iphone и тестовете
./diplay -m i2c:/dev/i2c-1:0x10 -t /dev/input/event0       # MFi чип по I2C
./diplay -m local:/път/до/папка -t /dev/input/event0        # identity.pk8 + certificate.p7b
```

Без MFi източник iPhone отказва CarPlay на `/auth-setup`.

Безжично (iPhone вече е сдвоен с медията по Bluetooth):

```sh
scripts/hotspot.sh wlan0 DiPlay "дълга-парола" 36 AA:BB:CC:DD:EE:FF -m i2c:/dev/i2c-1:0x10 -t /dev/input/event0
```

Скриптът вдига точка за достъп с hostapd и udhcpd, после пуска `diplay -w wlan0 -S … -K … -C … -B <iPhone>`.
diplay се свързва с iPhone по Bluetooth, минава iAP2 (идентификация, MFi, Wi-Fi данни, старт на сесия),
iPhone влиза в мрежата и отваря AirPlay; iAP2 продължава в тунела вътре в AirPlay.

Кабел (iPhone на USB):

```sh
make IMD=1           # с тригера през libimobiledevice
./diplay -m local:mfi -t /dev/input/event0 -u
```

На Linux ядрото (`cdc_ncm`) и usbmuxd вършат USB мултиплексирането, което DiPlay прави сам на Android, затова
кабелната връзка преизползва целия безжичен двигател: `-u` подканва iPhone към CarPlay (lockdown CarKit през
libimobiledevice), той вдига USB мрежов интерфейс (`usb0`, NCM) с реален IP, а mDNS + AirPlay + iAP2 тунелът
работят по него точно както по Wi-Fi — без hotspot, SSID или Bluetooth. Без `IMD=1` все пак тръгва, ако iPhone
сам покаже NCM. `make` строи и без libimobiledevice; само `-u` без тригер чака интерфейса.

Непроверено на истински iPhone: точното име на CarKit услугата (`src/usb.c`) и дали iPhone иска USB-транспорт в
идентификацията. Ако `usb0` не се вдигне, това са двете места за проверка на устройството.

## Тестова виртуална машина

Колкото може по-близо до медията: ARMv7 Cortex-A7, 2 ядра, 128 MB RAM, екран 1024×600, тъч, стерео звук.
Процесорът на медията е с изтрит надпис; по корпус (LQFP-128, вградена RAM) най-вероятно е Allwinner T113-S3
или SigmaStar SSD202D — и двата Cortex-A7 ×2 / 128 MB. QEMU емулира процесора софтуерно, така че е по-бавен от
истинския чип и няма хардуерен H.264 декодер — затова тестът е на 30 fps.

```sh
brew install qemu e2fsprogs squashfs
vm/make-disk.sh        # сваля Alpine armv7 и прави vm/disk.img
vm/run.sh build        # първо пускане: 1 GB RAM, инсталира компилатор и ffmpeg
vm/run.sh              # профил „медия“: 128 MB, прозорец 1024x600
vm/run.sh test         # без прозорец: компилира, пуска теста, изключва се
```

Вътре във VM: `/src/vm/guest/test.sh` компилира, пуска unit тестовете и два теста от край до край:

1. `replay` — само видео/звук пътя, със симулирани Wi-Fi паузи (300 ms на всеки 10 s) и 2% загубени пакети.
2. `diplay` + `fake_iphone` — „фалшив iPhone“ минава цялата безжична връзка: iAP2 начало (вместо по
   Bluetooth — по TCP), идентификация, MFi, Wi-Fi данни и старт на сесия; после AirPlay: сдвояване,
   криптиране, `/info`, MFi (с тестов сертификат), SETUP, криптирано H.264 видео, AAC музика и PCM звук
   със същите Wi-Fi паузи, iAP2 в тунела, `/feedback` и TEARDOWN. Завършва с `PASS`. Фалшивият iPhone ползва същия криптографски код, така че
   доказва, че двете страни са съгласни; съвместимостта с истински iPhone идва от това, че кодът е
   пренесен точно от работещия DiPlay — но истински iPhone още не е пробван.

Печата същите редове като DiPlay:

```
audio stats packets=485 lost=11 filled=110ms underruns=0
video stats rx=20.0fps shown=19.6fps late=19 dropped=0 maxGap=347ms delay=172ms
...
video stats rx=20.0fps shown=21.0fps late=19 dropped=0 maxGap=54ms delay=46ms
```

Измерено във VM (128 MB, 20 fps): паузите от 300 ms не губят кадри, закъснението се настройва само от
200 до ~46 ms, звукът няма прекъсвания, а загубените пакети се запълват с тишина. Процесът заема ~39 MB RAM.
При 30 fps емулираният процесор не смогва да декодира софтуерно (~22–28 fps) — на медията това трябва да
поеме хардуерният декодер. В пълната сесия с фалшивия iPhone: 20 fps без изпуснати кадри при паузите,
звук без прекъсвания (`underruns=0`, `xruns=0`), diplay заема ~19 MB RAM.

## Лиценз

GPL-3.0, като DiPlay/xcertplay, от които е пренесена логиката.

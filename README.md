# DiPlay за Linux

Apple CarPlay на Linux компютър: безжично (Wi-Fi + Bluetooth) или с USB кабел. Порт на
[DiPlay](https://github.com/shihabal3amri/DiPlay) (CarPlay приемник за Android коли) на C. На Ubuntu се
инсталира като нормално приложение с иконка в менюто; самата програма `diplay` върви и на малки Linux медии
(Bonroad 7", платка SY-9010-V2.2, ~128 MB RAM).

Стабилна версия: **v1**.

## Мултимедия за кола с една команда

Стар лаптоп като мултимедия: след включване на цял екран е **Car Launcher** (`launcher/`): CarPlay, Chrome,
терминал и настройки на колата (звук, екран, Bluetooth, Wi-Fi). На Ubuntu / Lubuntu:

```bash
sudo apt install -y git
```

```bash
git clone --recurse-submodules --shallow-submodules https://github.com/Denis-Dinkov/Linux-Carplay.git
```

```bash
cd Linux-Carplay && ./setup.sh --all
```

`setup.sh` слага инструментите, пуска тестовете, прави и инсталира двата пакета (`diplay` и
`car-launcher`), Google Chrome (`--chrome`) и автоматичен вход в Car Launcher след включване (`--autologin`,
за sddm и LightDM). Иска паролата за sudo. Обновяване: `git pull && ./setup.sh`. Подробности за launcher-а:
[launcher/README.md](launcher/README.md).

## Инсталиране на нова машина

Нужни са Wi-Fi и Bluetooth на компютъра и iPhone с включени Wi-Fi и Bluetooth. Тествано на Ubuntu 26.04
(Intel AX201 Wi-Fi); би трябвало да върви на Ubuntu 24.04 и по-нови.

**1. Инструменти за компилиране** (веднъж):

```bash
sudo apt install -y git build-essential pkg-config libavcodec-dev libavutil-dev libswscale-dev libswresample-dev libasound2-dev libssl-dev libbluetooth-dev libimobiledevice-dev
```

**2. Сваляне на v1:**

```bash
git clone --recurse-submodules --shallow-submodules --branch v1 https://github.com/Denis-Dinkov/Linux-Carplay.git
```

**3. Пакет и инсталиране:**

```bash
cd Linux-Carplay && make deb
```

```bash
sudo apt install ./diplay_1_amd64.deb
```

apt слага сам всичко нужно за работа: usbmuxd, GTK, wpa_supplicant, dnsmasq и драйвера за хардуерно
декодиране на видеото на Intel.

**4. Веднъж:** сдвоете iPhone с компютъра от Bluetooth настройките на компютъра. Ако ще слушате на Bluetooth
тонколона, излезте и влезте отново в системата (или пуснете `systemctl --user restart wireplumber`).

**5. Пускане:** менюто с приложения → **DiPlay** → **Свързване на телефона**. Първия път iPhone пита дали да
ползва CarPlay — разрешете. После DiPlay се свързва сам при всяко отваряне и когато iPhone дойде наблизо.

Добре е да знаете:

- **Wi-Fi.** DiPlay пуска собствена мрежа (`DiPlay-XXXX`), рутер не трябва. Сам проверява дали Wi-Fi картата
  може да пусне мрежа на 5 GHz и ако може, ползва 5 GHz (по-стабилно), иначе 2.4 GHz. Докато в настройките е
  включено „Остави хотспота включен“, Wi-Fi картата е заета от DiPlay и компютърът няма интернет по Wi-Fi.
- **Звук.** Отива към избрания в системата изход: тонколоните на компютъра, HDMI или Bluetooth тонколона.
  Изберете го преди свързване.
- **Екран.** CarPlay е на цял екран. Бутонът с колата в CarPlay връща към работния плот, „Отвори CarPlay“ в
  прозореца на DiPlay — обратно.
- **Резолюция** (Настройки → Дисплей): за малък екран в кола 800 × 480 или 1024 × 600; на голям екран по-висока
  резолюция дава по-рязка картина.
- **USB кабел:** кабел за данни, отключен iPhone, „Доверие“, после „Свързване с USB“.

Обновяване до по-нова версия (например v2): в папката `Linux-Carplay` пуснете
`git fetch --tags && git checkout v2 && git submodule update --init --depth 1 && make deb` и инсталирайте
пакета с командата, която `make deb` печата накрая.

Премахване: `sudo apt remove diplay` (`sudo apt purge diplay` трие и сдвояването в `/var/lib/diplay`).

Ако нещо не работи: Настройки → Диагностика → отчет, или файла `/run/diplay/diplay.log`.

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
| Bluetooth RFCOMM към iPhone (BlueZ) | `BluetoothRfcommDuplexStream` | `src/bt.c` | готово, тествано с iPhone; затваря се, щом CarPlay тръгне по Wi-Fi (`disableBluetooth`), както в DiPlay |
| Bonjour: обявяване `_airplay._tcp`, намиране на iPhone, `/ctrl-int/1/connect` | `CarPlayBonjour` | `src/mdns.c` | обявяването работи; намирането не е тествано |
| Wi-Fi точка за достъп | `WirelessHotspotManager`, `WifiChannelRanker` | `packaging/diplay-helper` (wpa_supplicant + dnsmasq); `scripts/hotspot.sh` за медията (hostapd) | готово, тествано с iPhone: 5 GHz / 80 MHz, когато картата позволява, иначе 2.4 GHz |
| Кабел USB: CarPlay режим, iAP2 в `com.apple.carkit.service`, AirPlay по NCM (IPv6) | `IphoneUsbHost`, `LockdownCarKitClient`, `Iap2WiredControlClient` | `src/usb.c`, `src/iap2.c` | написано, в процес на тест с iPhone |

## Програмата

Командата `diplay` (инсталира се с пакета) е за напреднали и за медии без работен плот.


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
make diplay IMD=1    # нужни: libimobiledevice, usbmuxd
sudo ./diplay -m local:mfi -t /dev/input/event0 -u
```

Както в DiPlay, на три стъпки:

1. **CarPlay режим.** iPhone първоначално предлага само снимки, звук, usbmux и hotspot. diplay му праща
   vendor заявка `0x52`. iPhone се свързва наново с допълнителна конфигурация: usbmux + CDC NCM + Apple
   Ethernet. Тя се избира през sysfs (`bConfigurationValue`).
2. **NCM мрежа.** Ядрото (`cdc_ncm`) я прави мрежов интерфейс. diplay го вдига; CarPlay върви по IPv6
   link-local (`fe80::…`), без DHCP и IPv4. Интерфейсът на Personal Hotspot (`ipheth`) не е този.
3. **iAP2 вътре в `com.apple.carkit.service`** (Lockdown през usbmuxd): идентификация с USB транспорт,
   MFi, захранване, абонаменти. На `CarPlayAvailability` diplay отговаря с `CarPlayStartSession` с адреса си
   и порта на AirPlay. iPhone отваря AirPlay към него по NCM. От там нататък е същият двигател като безжичния,
   без mDNS и без iAP2 тунел.

Трябва root (USB заявката, sysfs, вдигане на интерфейса). Всичко останало е в програмата: ако iPhone не е
сдвоен, показва запитването „Trust“ и чака до 2 минути; казва на NetworkManager да не пипа CarPlay интерфейса;
превключва на свободна текстова конзола, за да не я покрива десктопът, и при изход връща предишната.
Пуска се направо от терминал в десктопа; Ctrl+Alt+F2 (или F1) връща към десктопа.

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

## Стабилност и производителност

С фалшив iPhone, без телефон и кабел (на Ubuntu лаптопа: `sudo apt install ffmpeg` веднъж):

```sh
sudo MINUTES=30 PCM=plughw:0,0 scripts/soak_fake.sh   # лаптоп
vm/run.sh soak 30                                     # VM, профил „медия“ (128 MB)
```

1. **AddressSanitizer + UBSan** (само с glibc, т.е. на лаптопа): `test_proto` и 60 s сесия; спира на всяко
   писане/четене извън паметта, използване след освобождаване и недефинирано поведение. В VM-а (musl) се
   пропуска: там Valgrind дава фалшиви тревоги.
2. **Soak:** видео + звук с Wi-Fi паузи и 2% загубени пакети на UBSan компилация; паметта (RSS) и процесорът
   се записват на всеки 30 s в `soak.csv`.
3. **Прекъсвания:** 30 сесии, убити с `kill -9` в случаен момент, после една нормална. diplay трябва да оцелее
   и паметта да не расте с повече от 4 MB.

Накрая пише `SOAK PASS` или `SOAK FAIL` с причината. Измерено във VM-а: RSS ~33 MB, стабилен.

С истински iPhone:

```sh
make diplay IMD=1 SAN=1       # AddressSanitizer + UBSan; без SAN=1 за нормалната скорост
sudo scripts/soak.sh          # пуска diplay, пише soak.csv; Ctrl+C дава обобщение
```

Ръчни сценарии: музика + навигация 1–2 часа; изваждане и вкарване на кабела 10 пъти; заключване и
отключване на телефона; входящо обаждане; Siri; превключване между приложения. След всеки: картината и звукът
се връщат без рестарт на програмата.

## Лиценз

GPL-3.0, като DiPlay/xcertplay, от които е пренесена логиката.

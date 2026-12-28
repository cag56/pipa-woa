# Власна збірка UEFI-образу r13a (v0.1 ЧЕРНЕТКА, ПРИВАТНО)

> [!WARNING]
> **Draft, not available.** Old Ukrainian text, kept as a record; the English file next to it says the same. There is no
> installer and no package. The current state is in the [project README](../../README.md).
>
> **Чернетка, недоступно.** Старий текст, збережений як запис. Інсталятора й пакета немає.

Статус: приватна чернетка за нашими записами збірок. Нічого не опубліковано. Ми **не постачаємо жодного образу прошивки**: кожен UEFI-образ pipa
містить блоби Qualcomm/Xiaomi з бази. Постачався б лише **патчер** (наші джерела DXE, наші джерела SSDT, `w2patch.py`, `acpicheck.py`), а базовий образ
ви берете самі. Образи запускаються лише через `fastboot boot` (див. INSTALL-WINDOWS, запобіжники).

## 0. Спершу чесне уточнення: базу ми НЕ збираємо з Mu-Silicium

- Наші образи - це **двійковий патч** готового спільнотного образу, а не перезбірка Mu-Silicium. База - файл
  `pipa_uefi-v1.img` (**sha256 `312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22`**), двійкова збірка від «randomux69»
  (посилання: github.com/RandomUx69/Port-Windows-11-Xiaomi-Pad-6). Це похідна Mu-Silicium/Mu-Qcom (епоха Mu-Qcom 2.2-2.3, висновок за вмістом, а не
  за написом). У наших записах: «сирців немає, URL релізу невідомий».
- Репозиторій і коміт/тег апстріму цієї бази: **потребує уточнення** (не записано). Проєкт: github.com/Project-Silicium/Mu-Silicium. Наше приватне
  приватне дзеркало - лише копія для читання; його HEAD не є комітом, з якого зібрано базу.
- Три релізні образи Mu-Silicium для pipa (`Mu-pipa.img` 2.2 sha `9bd1a70a...`, `Mu-pipa_6GB.img` / `Mu-pipa_8GB.img` 2.3) лежать в архіві, але наш
  ланцюжок **на них ніколи не будувався**. Чи прийме їх `w2patch.py` (потрібна та сама розкладка FV), **не перевірено**. `w2patch.py` відмовляється від
  бази, чий хеш не збігається з `--base-sha256`; для іншої бази подайте власний хеш і оцініть результат `acpicheck.py` (крок 6). Нічого нижче не
  обіцяє роботи на іншій базі.
- Тож «зібрати еквівалент D2» нижче означає: взяти базу, застосувати наші патчі по порядку й порівняти **структуру** з еталонними звітами.

## 0b. Патчер: один скрипт замість ручного ланцюжка (v0.1 ЧЕРНЕТКА)

У цій чернетці ланцюжок із розділу 3 автоматизовано в `uefi/patcher/` (`pipa_uefi_patch.py`, `chain.json`; див. `uefi/patcher/README.md`). Там лише наші джерела,
хеші й описи байт-патчів, **жодного образу чи вендорського бінарника**. Базовий образ приносите ви; скрипт відмовляє (код 2), якщо його sha256 не
`312a1efd...1d22`, якщо будь-який вхід (наш DXE `.efi`/`.depex`, наш SSDT `.aml`) відрізняється від зафіксованого хеша, або якщо каталог результату не новий/не порожній.
Він ніколи не перезаписує вхід, не викликає fastboot і перевіряє кожну стадію `acpicheck.py` (потрібен `RESULT: PASS`).

```sh
python3 -I uefi/patcher/pipa_uefi_patch.py --list
bash uefi/patcher/build-dxe.sh <каталог edk2> ./inputs <дерево linux для genphy.py>      # наші DXE з джерел (Linux, див. розділ 4)
python3 -I uefi/patcher/pipa_uefi_patch.py --base pipa_uefi-v1.img --target r13a --inputs ./inputs \
    --lzma <edk2>/BaseTools/Source/C/bin/LzmaCompress --out-dir ./out --iasl iasl
```
Результат: `out/pipa_uefi-r13a.img` і `out/report.txt` (sha256 кожного кроку, порівняння з нашим еталоном). Стадії: `v1 -> d2 -> r13 -> r13a`
(r13a - образ, на якому перевірено звук), далі `r13a -> r13a-kep-ge80 -> r13a-kep-ge80-p1` (основний образ) і, **ЕКСПЕРИМЕНТАЛЬНО**, `d2 -> ps2 -> kep-ge80 -> kep-ge80-p1`.

**Основний образ `r13a-kep-ge80-p1` (sha256 `b880763ee716449b5c47c0648d448e758543ba13405db32a3985f279bffcdf9f`) = r13a + виправлення KEP для BSOD 0xA0 при вимкненні.** Патчить 9 байтів `BdsDxe` у RAM (хук winload на +0x80, шелкод KEP лише з MEM_PROTECT). Збірка: `--start r13a --base <ваш r13a> --target r13a-kep-ge80-p1 --lzma ...` (або від `v1`). На нашому планшеті завантажувався 19.12.2026 (бут 10): чисте вимкнення тричі (двічі з цим образом), без 0xA0. Три випадки - мала вибірка. Варіанти ProfileSelect (`ps2`, `kep-ge80`, `kep-ge80-p1`) ЕКСПЕРИМЕНТАЛЬНІ й вимагають `--allow-experimental` (`cd47f117` завантажували раз, з профілем D2). Відкат: завантажити r13a або D2 (патч живе лише в RAM; лише `fastboot boot`).

### Що реально перевірено (ноутбук, Windows, Python 3.12, liblzma 5.8.4 із Git for Windows; чесно)
| Запуск | Результат |
|---|---|
| D2 -> ps2 -> kep-ge80 -> kep-ge80-p1 (наш D2 + наш готовий DXE ProfileSelect + SSDT, витягнуті з наших образів r13a/r13b, усі хеші зафіксовані) | **побітово збігається** з нашим `r13a-ps2-kep-ge80-p1` (`cd47f117...`); також ps2 -> p1 окремо |
| **r13a -> r13a-kep-ge80 -> r13a-kep-ge80-p1** (наш r13a, liblzma 5.8.4, 20.12.2026, тест у `uefi/patcher/tests`) | **побітово збігається** з нашим основним образом `b880763e...` (acpicheck PASS на обох кроках). Збирається з НАШОГО файлу r13a; з власноруч зібраного r13a з іншим кодувальником LZMA очікуйте `SAME CONTENT`, а не побітовий збіг |
| r13 -> r13a | ті самі розпаковані томи, що в нашому r13a, але **не** побітово: наш r13a стиснуто edk2 `LzmaCompress`, на ноуті лише liblzma (інші байти кодувальника). З edk2 `LzmaCompress` очікуємо побітовий збіг, **не пробували** |
| D2 -> ps2 | те саме (однаковий розпакований вміст, інші байти LZMA) |
| відмови (хибний sha бази, підмінений вхід, наявний out-каталог, експериментальне без прапора, невідома стадія) | усі відхилені, нічого не записано (`uefi/patcher/tests/test_refusals.py` + ручні запуски) |
| **v1 -> D2** (MCFG, RTCInfo, RTCTime, кадр MSI, Vreg) | **НЕ перевірено**: на ноуті розробки немає `pipa_uefi-v1.img`. Написано за нашим рецептом CI, не запускалось |
| збірка наших DXE (`build-dxe.sh`), PipaPcieDxe для r13 | **НЕ перевірено**: на ноуті немає aarch64-тулчейна; стадію r13 не запускали |
| компіляція SSDT з нашого ASL через `iasl` | **НЕ перевірено**: на ноуті немає `iasl`. `dspc.asl` у репо відрізняється від джерела, з якого зібрано r13a (прогалина 5); якщо ваш `iasl` дасть інші байти, скрипт відмовить без `--accept-own-build` |
| відтворення другою людиною | ніколи не робилось |

З іншим компілятором ваші байти DXE відрізнятимуться від наших: використовуйте `--accept-own-build` (образ тоді оцінюється `acpicheck` і розпакованим вмістом, а не нашим хешем).
RTC-блоб `RTCInfo-default.bin` - дані конкретного пристрою, не в git; D2 відтворює наш хеш лише з тим самим блобом.

## 1. Що потрібно

- Linux (ми використовуємо Fedora aarch64 на самому планшеті, рівень користувача, без sudo; крос-збірка на Ubuntu x86_64 у CI теж працювала).
- `gcc` (рідний aarch64 або `gcc-aarch64-linux-gnu` + `GCC5_AARCH64_PREFIX=aarch64-linux-gnu-`), `uuid-dev`, `acpica-tools` (`iasl`), Python 3, `git`.
- edk2 тег `edk2-stable202405`, коміт **`3e722403cd16388a0e4044e705a2b34c841d76ca`**, з готовим BaseTools (з gcc 16 нам знадобилось
  `CC='gcc -std=gnu17' EXTRA_OPTFLAGS=-Wno-error`). Потрібен `BaseTools/Source/C/bin/LzmaCompress`.
- Базовий образ вище (не постачається; беріть у його видавця; саме тому ми даємо лише патчер).
- Наші джерела (приватний репо `cag56/pipa-woa`: `uefi/`, `drivers/pipadsp/acpi/`, `drivers/pipaaw/acpi/`) та інструменти патчу (розділ 3).

## 2. Отримати й перевірити базу

```sh
sha256sum pipa_uefi-v1.img     # має вивести 312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22
```
Хеш інший - у вас інша база: зупиніться. Кожен виклик `w2patch.py` нижче повторює `--base-sha256` і відмовляє при розбіжності.
Опублікованого апстрімом SHA256 цього образу ми не знаємо (потребує уточнення); значення вище - хеш файлу, який ми отримали.

## 3. Ланцюжок патчів (кожен крок = один запуск `w2patch.py` на попередньому образі)

| Образ | Додає | Наш вхід | Еталонний sha256 (наша локальна збірка на Fedora) |
|---|---|---|---|
| A | v1 + MCFG як нова RAW-секція FFS `AcpiTables` | `uefi/acpi/pipa-MCFG.asl` -> `iasl` -> `.aml` | збірка CI `d30add92...` |
| B | A + `PipaRtcInfoDxe` | `uefi/PipaRtcPkg/PipaRtcInfoDxe` (+ необов'язковий 12-байтний блок `RTCInfo`, залежить від пристрою, не постачається) | збірка CI `fe04a0c9...` |
| C | B + `PipaRtcTimeDxe` | `uefi/PipaRtcPkg/PipaRtcTimeDxe` | `cf9aa43ad17a...` |
| D1 | C + GIC MSI frame у MADT | `uefi/tools/madt_msi.py --base 0x17A10000 --spi-base 0x320 --spi-count 0x60` на витягнутій APIC, далі `--acpi-replace` | `59e2d8aa...` |
| **D2** | D1 + `PipaVregDxe` (один голос RPMh, лінія `ldoa16` 3024 мВ) | `uefi/PipaRtcPkg/PipaVregDxe` | **`4c6a99186caecf8bcc9dc520bb5460ebcea0338ae0a9dd16b97e78f3282f7574`** |
| **r13** | D2 + `PipaPcieDxe` (PCIe0, маршрут SMMU, таблиця BDF->SID, SSDT `PIPAPCI0` усередині DXE) | `uefi/PipaRtcPkg/PipaPcieDxe`, прапорці в розділі 4; таблиця PHY з `genphy.py` (дані GPL-2.0 з дерева Linux, не постачаються) | `7457eff2be36800bca865e8b2c96ec666f9772b30ee966eea278618e019b2f77` |
| **r13a** | r13 + один SSDT `PIPADSP0` (`\_SB.DSPC`, `_HID PIPA0008`) як нова RAW-секція `AcpiTables` | `SSDT-PIPADSP0-01.aml` (92 Б), `--acpi-add` | **`df48d2573b1b8d24903009f341cc07128c4cc5ad9adc05211778a29c74db1492`** |
| r13b (для v0.1 не потрібен) | r13a + SSDT `PIPAAUD0` (`PIPA0007`) | `SSDT-PIPAAUD0-01.aml` | `520696323c2f...9458` |

Примітки:
- **Хеші D2 / r13 / r13a вище - з нашої локальної збірки на Fedora** (рідний aarch64 gcc 16.2.1, GCC5 RELEASE, edk2 3e722403). Ті самі джерела, зібрані в CI
  на Ubuntu крос-компілятором, дають інші байти (CI D2 = `64686c87...`). Інший компілятор дає інший `.efi`, тож **не очікуйте того самого фінального sha256**;
  очікуйте ту саму структуру (крок 6). На нашій Fedora D2 відтворено побітово (дві збірки, `cmp`).
- D2 = база + MCFG + RTCInfo + RTCTime + MSI frame + Vreg, у цьому порядку; A..D1 - проміжні образи, окремо вже не вживаються. Еталонні звіти `acpicheck`
  для C->D1 і D1->D2 лежать у нашому приватному `images/uefi/D2/`.
- Опції `w2patch.py`: `--base --base-sha256 --lzma <LzmaCompress> --out --report`, далі за кроком `--mcfg`, `--dxe-efi/--dxe-depex/--dxe-guid/--dxe-name`
  (новий DXE FFS), `--dxe-raw` (типовий RTCInfo), `--acpi-replace` (APIC), `--acpi-add` (SSDT).
- GUID з наших логів: `PipaPcieDxe` = `9b4e1c27-6a3d-4f85-b2e9-0c7d5a18f364`; `PipaProfileSelectDxe` (необов'язково, розділ 8) = `c4a7d1e5-52b8-4f3a-9d06-7e1b3a9f8c20`;
  решта - з рядка `FILE_GUID` кожного `.inf`.

## 4. Збірка наших DXE-модулів (з джерел)

```sh
export WORKSPACE=$PWD/ws PACKAGES_PATH=<edk2>:<pipa-woa>/uefi EDK_TOOLS_PATH=<edk2>/BaseTools
source <edk2>/edksetup.sh BaseTools
python3 -I <pipa-woa>/uefi/tools/genphy.py <linux>/drivers/phy/qualcomm > <pipa-woa>/uefi/PipaRtcPkg/PipaPcieDxe/PipaPciePhyTbl.h   # лише для r13
build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc                       # PipaRtcInfoDxe, PipaRtcTimeDxe
build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc -m PipaRtcPkg/PipaVregDxe/PipaVregDxe.inf
build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc -m PipaRtcPkg/PipaPcieDxe/PipaPcieDxe.inf \
  -D PIPA_PCIE_MAX_STEP=9 -D PIPA_D3F_SSDT=1 -D PIPA_D3F_OEMID=1 -D PIPA_PCIE_SMMU_BYPASS=8 \
  -D PIPA_PCIE_HALT=0 -D PIPA_PCIE_SMMU8_WIN=1 -D PIPA_PCIE_BDF_WRITE=1
```
Кожна збірка лишає `X.efi` і `X.depex` у `Build/.../OUTPUT/`; саме ці два файли йдуть у `w2patch.py`.
Перевірка безпеки, яку ми робили: `python3 -I uefi/tools/check_vote.py PipaVregDxe.efi --expect present` (двійник `-D PIPA_VREG_DRY=1` має дати `--expect absent`).

## 5. Зробити r13a

1. Скомпілювати SSDT: `iasl` на `drivers/pipadsp/acpi/dspc.asl` (наш r13a: iasl 20260930; результат: OEM `PIPA` / `PIPADSP0` rev 1, 92 байти).
2. Останній крок виконати `w2patch.py` із `--acpi-add` (тепер у репо, `uefi/tools/`):
```sh
python3 -I w2patch.py --base pipa_uefi-r13.img \
  --base-sha256 7457eff2be36800bca865e8b2c96ec666f9772b30ee966eea278618e019b2f77 \
  --lzma <edk2>/BaseTools/Source/C/bin/LzmaCompress \
  --acpi-add SSDT-PIPADSP0-01.aml --out pipa_uefi-r13a.img --report r13a-report.txt
```
   Очікувані рядки логу: `repack self-test: OK`; `AcpiTables FFS: + RAW SSDT OEM PIPA /PIPADSP0 rev 0x1 (92 B ...) ... old sections byte-identical`;
   `DXE FV len 0xc10000 ... used 0xc0fb70 -> 0xc0fbcc`.

## 6. Перевірка (порівняння в стилі check.ps1)

Усе, крім задуманої зміни, має лишитись побайтно тим самим:
```sh
python3 -I acpicheck.py --outdir out/acpi --expect-added SSDT pipa_uefi-r13.img pipa_uefi-r13a.img
```
Очікується: `RESULT: PASS`; `APIC/DSDT/FACP/GTDT/MCFG` однакові, `SSDT` нова; DXE FV 180 файлів, 179 побайтно однакових, змінений лише `AcpiTables` 7802 -> 7898 Б;
FD stub, довжина FD, DTB, зовнішній FV `SEC` і `uefiplat.cfg` однакові. Далі порівняйте sha256 ваших D2/r13/r13a з розділом 3: збіг означає еквівалентний
набір інструментів; сама розбіжність не є помилкою, помилка - **структурна** розбіжність. Наш приватний `check.ps1` (набір `uefi-ps1`) робить подібну
перевірку образу ProfileSelect проти D2/r13/r13a/r13b (хеші файлів набору, потім порівняння ACPI/DXE) і друкує `RESULT: PASS`.

## 7. Входи патчера та їхні хеші

| Вхід | Що | sha256 | У git? |
|---|---|---|---|
| `pipa_uefi-v1.img` | база, не наша, містить блоби | `312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22` | НІ, ніколи |
| `SSDT-PIPADSP0-01.aml` | SSDT, `PIPA0008` | `0d56ac4c2b1eade8b1b1839341628268fda05c95ae0c3ffe53164f094fb90c9a` | зібрано з нашого `drivers/pipadsp/acpi/dspc.asl` (див. прогалину 5) |
| `SSDT-PIPAAUD0-01.aml` | SSDT, `PIPA0007` (лише r13b) | `06557b636ea421a0aebe683bda557c7535a01f332f98f2bdb107079c598120dd` | зібрано з нашого `drivers/pipaaw/acpi/amps.asl` |
| `PipaPcieDxe` `.efi` / `.depex` (r13) | DXE | `cca4db1f8fc9ecba0a87c48a45426978dfcfa8522c90484809e0dcd33fe9dba0` / `0079f088c8df4e4ececd385bcef119eedbcea87256c7ae57a71af3c340d83b9d` (зібрано з коміту `3c9970f3`, edk2 3e722403) | зібрано з джерел у `cag56/pipa-woa` `uefi/` |
| `PipaVregDxe` `.efi` | DXE (файл depex має той самий sha, що вище) | `9077be9f44eb2862866b2791d93e93aa1a9454ccf3253b496e958c09688f7cb1` | зібрано з джерел, той самий репо |
| `PipaVregDxe-dry.efi` | діагностичний двійник, не голосує | `ba6f5bf9732ee7ead52aab1bca1049ee2a7f215be91a2faa824b1df264cd7e20` | те саме |
| `w2patch.py` | патчер | `1d95ad22350ab4d14cde20bb5f2b8d082c3d635a0f6d495e20a5d3b637912ab5` (репо `uefi/tools/`, з `--dxe-bytepatch`/`--lzma liblzma:`) / `3f88a419...` (збірка r13a) | наш |
| `acpicheck.py` | порівнювач | `47725ef9554d3f0a363de0cf5ab1386c5a5ec887a4e1281599e47a1064d03a57` | наш |

Наші власні бінарники (`.efi`, `.aml`) похідні від наших джерел; чи можна їх комітити - **окреме рішення**. Краще перезбирати. Жодних `.img`, `.mbn`
і вендорських файлів у git.

## 8. Необов'язково: ProfileSelect (один образ, профіль із файлу)

`PipaProfileSelectDxe` (приватний набір `uefi-ps1`; образ `ProfileSelect-v2` sha `ffa358d9...6b6d`) = D2 + один DXE, що читає `\EFI\pipa\profile.txt` на ESP
(лише читання) і встановлює SSDT обраного профілю на ReadyToBoot. **На залізі ще не бутався; у v0.1 не входить.** `build-ps1.sh` набору показує точну
збірку DSC/INF, фіксує edk2 `3e722403` і sha D2, збирає двічі й порівнює `cmp`.

## 9. Прогалини (не задокументовано або не перевірено)

1. Репозиторій, коміт або тег апстріму бази randomux69: **потребує уточнення**; опублікованого SHA256 апстріму в наших записах немає.
2. URL бази в нас немає (сторінка релізу невідома). Без неї нічого тут не запустити; для третьої особи це блокер.
3. Локальні обгортки (`make-r13win.sh`, `build-r13a.sh`) лежать на планшеті з Fedora (`~/projects/pipa-uefi-r13-wt`) і перелічені за хешем у
   `images/uefi/r13*/SHA256SUMS`; команди вище відновлено з їхніх логів, `build-ps1.sh` набору й `docs/BUILDING.md`, повторно не запускались.
4. (Закрито в цій чернетці) `uefi/tools/w2patch.py` і `uefi/tools/acpicheck.py` у репо тепер новіші версії (`--acpi-add`, `--expect-added`, `--dxe-bytepatch`, `--lzma liblzma:...`, `--dxe-replace`, `--dxe-ssdt`); обгортка `uefi/patcher/` викликає їх. Їхні sha256 відрізняються від наведених у розділі 7 (новіші інструменти).
5. `drivers/pipadsp/acpi/dspc.asl` у репо (sha `b90d6df8...`) не збігається побайтно з джерелом, з якого зібрано r13a (`8b13b727...`); еквівалентність
   скомпільованого AML повторно не перевірялась.
6. Перезбірку r13a з нуля другою людиною ніхто ніколи не робив.

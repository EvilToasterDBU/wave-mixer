# Wave Mixer

[English README](README.md)

Микшер PipeWire для Linux от EvilToasterDBU aka toshtaru. Основан на
[qpwgraph](https://gitlab.freedesktop.org/rncbc/qpwgraph) от rncbc aka Rui Nuno Capela.
Лицензия GPL-2.0-or-later.

[Скачать для Linux](https://github.com/EvilToasterDBU/wave-mixer/releases/latest) · [Сайт](https://wavemixer.toshta.su)

## Установка и обновление

Автоматическая установка для Arch, CachyOS, EndeavourOS, Garuda, Ubuntu
24.04+, Debian 13+ и Fedora на x86_64 и ARM64

```sh
curl -fsSL https://wavemixer.toshta.su/install.sh | bash
```

[Установщик](docs/install.sh) требует интерактивный терминал и права
администратора. Для проверки определения системы скачайте скрипт и выполните
`bash wave-mixer-install.sh --dry-run`.

### Ручное подключение репозитория

Скачайте ключ и проверьте отпечаток

```sh
curl -fsSLo wave-mixer.asc https://wavemixer.toshta.su/packages.asc
gpg --show-keys --with-fingerprint wave-mixer.asc
```

Отпечаток основного ключа должен совпадать с
`259E 62A3 4005 ACBE A792 FF6C E8BA C9C6 F63E 8BBC`. При несовпадении
остановите установку.

**Arch / CachyOS / EndeavourOS / Garuda**

```bash
sudo pacman-key --add wave-mixer.asc
sudo pacman-key --lsign-key 259E62A34005ACBEA792FF6CE8BAC9C6F63E8BBC
printf '\n[wave-mixer]\nSigLevel = Required DatabaseRequired\nServer = https://wavemixer.toshta.su/arch/$arch\n' | sudo tee -a /etc/pacman.conf
sudo pacman -Syu wave-mixer
```

Добавляйте секцию репозитория только один раз. Команды рассчитаны на Bash.

**Ubuntu 24.04+ / Debian 13+**

```sh
sudo install -d -m 755 /etc/apt/keyrings
sudo install -m 644 wave-mixer.asc /etc/apt/keyrings/wave-mixer.asc
echo 'deb [signed-by=/etc/apt/keyrings/wave-mixer.asc] https://wavemixer.toshta.su/apt/ ./' | sudo tee /etc/apt/sources.list.d/wave-mixer.list
sudo apt-get update
sudo apt-get install wave-mixer
```

**Fedora**

```sh
sudo install -d -m 755 /etc/pki/rpm-gpg /etc/yum.repos.d
sudo install -m 644 wave-mixer.asc /etc/pki/rpm-gpg/wave-mixer.asc
sudo rpm --import /etc/pki/rpm-gpg/wave-mixer.asc
printf '[wave-mixer]\nname=Wave Mixer\nbaseurl=https://wavemixer.toshta.su/rpm/\nenabled=1\ngpgcheck=1\nrepo_gpgcheck=1\ngpgkey=file:///etc/pki/rpm-gpg/wave-mixer.asc\n' | sudo tee /etc/yum.repos.d/wave-mixer.repo
sudo dnf install wave-mixer
```

Обновляйте программу через менеджер пакетов системы. Можно скачать файл нужной
архитектуры из [релизов](https://github.com/EvilToasterDBU/wave-mixer/releases/latest).
Для установки Flatpak с обновлениями подключите подписанный репозиторий

```sh
flatpak remote-add --user --if-not-exists wave-mixer https://wavemixer.toshta.su/wave-mixer.flatpakrepo
flatpak install --user wave-mixer su.toshta.wave-mixer
flatpak run su.toshta.wave-mixer
flatpak update --user su.toshta.wave-mixer
```

Отдельный Flatpak можно установить через `flatpak install --user FILE.flatpak`. Для AppImage
выполните `chmod +x FILE.AppImage` и запустите файл. DEB и RPM устанавливаются
через `sudo apt install ./FILE.deb` и `sudo dnf install ./FILE.rpm`.
Отдельные сборки не обновляются через системный репозиторий.

## Использование

Строки матрицы — источники, столбцы — выходы. Нажмите + для подключения
маршрута и Linked для отключения. Ползунок и динамик ячейки управляют
громкостью и отключением звука конкретного маршрута. Настройки сохраняются
автоматически. Для независимых уровней оставьте Wave Mixer в трее.

Создайте группу через меню «Микшер», затем переместите источник через ПКМ.
Новые потоки того же приложения попадут в группу автоматически. Громкость
группы масштабирует уровни её источников. Значок группы можно выбрать через ПКМ.

Для восстановления при входе включите «Микшер → Запускать при входе».
Для Flatpak настройте автозапуск в параметрах рабочего стола. Язык выбирается
в меню «Микшер → Язык» и применяется после перезапуска.

## Сборка

Установите зависимости qpwgraph, Qt 6, заголовки libpulse и Ninja. Для работы
нужны PipeWire и pipewire-pulse.

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/src/wave-mixer
```

# IPTV Player (`player_iptv`)

Lecteur IPTV natif en **C++20 + Qt6 Widgets + libmpv + SQLite3 (FTS5)**, conçu pour fonctionner sur **Windows** et **Linux** (notamment sur des machines modestes avec **4 Go de RAM**).

## Choix techniques (optimisation 4 Go RAM)

- **Moteur vidéo `libmpv`** (`vo=libmpv`, décodage matériel `hwdec=auto-safe` configurable) avec buffer réseau borné (`demuxer-max-bytes`, réglable de 4 à 64 Mo).
- **Téléchargement & parsing M3U Plus en streaming** (`PlaylistDownloader`, `M3uParser`) : écriture directe sur disque via `QSaveFile` et lecture ligne par ligne sans charger la playlist complète en mémoire.
- **Stockage SQLite3 + FTS5** (`ChannelDatabase`) : cache SQLite borné (~8 Mo), indexation plein texte insensible aux accents, favoris et historique persistants.
- **Interface virtualisée** (`ChannelListModel` + `QListView::setUniformItemSizes`) : cache LRU borné à 6 pages × 100 chaînes (600 entrées max en RAM) et cache logos (`LogoCache`) borné à 128 icônes `32×32` en RAM et 50 Mo sur disque.

## Configuration de la playlist M3U

Au premier lancement :
1. Cliquez sur **`URL M3U`**.
2. Collez votre lien M3U / Xtream Codes et cochez *« Télécharger la playlist maintenant »*.
3. Vos paramètres (y compris l'URL M3U) sont enregistrés localement dans le fichier `config.json` du profil utilisateur (`%APPDATA%/player_iptv` sous Windows, `~/.config/player_iptv` sous Linux) — jamais dans le code source.

## Raccourcis clavier

| Raccourci | Action |
| :--- | :--- |
| `Espace` | Lecture / Pause |
| `F` / `F11` / Double-clic vidéo | Plein écran |
| `Échap` | Quitter le plein écran |
| `M` | Couper / Rétablir le son |
| `B` | Afficher / Masquer le panneau latéral |
| `Ctrl+F` | Rechercher une chaîne, un film ou une série |
| `PageUp` / `PageDown` | Chaîne précédente / suivante (zapping rapide) |

## Compilation et tests

### Windows (MSYS2 UCRT64)

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Pour générer le bundle autonome (`dist\player_iptv-windows-x64`) :

```powershell
.\packaging\package_windows.ps1
```

### Linux (Debian / Ubuntu)

Installez les dépendances système :

```bash
sudo apt update && sudo apt install -y \
  qt6-base-dev libmpv-dev libsqlite3-dev cmake ninja-build pkg-config g++
```

Compilez et lancez les tests (ajoutez `--deb` pour créer un paquet `.deb`) :

```bash
chmod +x packaging/build_linux.sh
./packaging/build_linux.sh
# Ou pour générer dist/player-iptv_0.1.0_amd64.deb :
./packaging/build_linux.sh --deb
```

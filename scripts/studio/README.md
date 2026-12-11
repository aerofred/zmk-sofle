# Lire le keymap du clavier (ZMK Studio)

`read_keymap.py` lit le keymap enregistré sur le clavier par USB, avec le protocole de ZMK Studio, et le convertit en syntaxe `.keymap`. Il n'envoie que des requêtes de lecture : le clavier n'est jamais modifié.

## Prérequis

- La moitié gauche flashée avec le firmware `eyelash_sofle_studio_left`, branchée en USB.
- ZMK Studio (application ou web) fermé, sinon le port série est occupé.
- Python 3.10+ :

```sh
python -m venv .venv
.venv/Scripts/pip install -r scripts/studio/requirements.txt   # Windows
# .venv/bin/pip install -r scripts/studio/requirements.txt     # macOS / Linux
```

## Utilisation

```sh
python scripts/studio/read_keymap.py            # affiche les couches lues
python scripts/studio/read_keymap.py --write    # met à jour config/eyelash_sofle.keymap
python scripts/studio/read_keymap.py --port COM4 --dump keymap.json
```

Le port est détecté automatiquement (VID/PID USB de ZMK) ; `--port` permet de le forcer.

`--write` ne remplace que le contenu des blocs `bindings = < ... >;` de chaque couche. Le reste du fichier (behaviors, `sensor-bindings`, `display-name`, réglages souris) n'est pas modifié : ZMK Studio n'expose pas ces informations.

## Limites

- Seuls les behaviors présents dans ce firmware sont décodés. Si un behavior inconnu apparaît, le script s'arrête et affiche son nom. Un code HID inconnu est écrit en hexadécimal.
- Les mouvements souris sont décodés avec `ZMK_POINTING_DEFAULT_MOVE_VAL = 1000` et `SCRL_VAL = 10`, les valeurs définies en tête du keymap. Si tu les modifies, mets à jour `MOVE_VAL` / `SCRL_VAL` dans le script.
- Le nombre de couches du fichier doit correspondre à celui du clavier. Si tu ajoutes ou supprimes une couche dans ZMK Studio, ajoute ou supprime aussi le bloc correspondant dans le fichier avant d'utiliser `--write`.

`proto/` contient les définitions de [zmk-studio-messages](https://github.com/zmkfirmware/zmk-studio-messages) (licence MIT, commit `6cb4c28`). Elles sont compilées automatiquement à chaque lancement.

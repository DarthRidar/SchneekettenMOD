# TikSave

Android-App, die im **Teilen-Menü von TikTok** erscheint und Videos, MP3-Audio und
Foto-Slideshows **ohne Wasserzeichen** herunterlädt.

## Benutzung
1. APK aus dem Actions-Tab (Artifact `TikSave-apk`) oder dem Release laden und installieren
   (Installation aus unbekannten Quellen erlauben).
2. In TikTok bei einem Video auf **Teilen** tippen und **TikSave** wählen
   (ggf. unter „Mehr“). Alternativ Link kopieren und in der App einfügen.
3. Gewünschtes Format wählen: Video, HD-Video, MP3 oder Bilder.
   Dateien landen in `Movies/TikSave`, `Music/TikSave` bzw. `Pictures/TikSave`.

## Technik
Reines Java, keine Abhängigkeiten. Der Link wird über die öffentliche API von
tikwm.com aufgelöst; Downloads laufen über den Android-DownloadManager.
Ändert oder sperrt der Dienst seine API, muss `MainActivity.API` angepasst werden.

## Hinweis
Nur für eigene Inhalte bzw. mit Erlaubnis der Urheber verwenden. Urheberrecht und
TikTok-Nutzungsbedingungen beachten.

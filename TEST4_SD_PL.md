# PotatoCam TEST 4 SD — pierwsza wersja eksperymentalna

## Uruchomienie
- Nie wkładaj karty zawierającej ważne pliki. Użyj zapasowej, pustej SDHC 8–32 GB FAT32; wyłącz zasilanie przed włożeniem.
- W panelu Camera zatrzymaj podgląd i VLC, uruchom „Test karty (tylko odczyt)”. Wymagane: stan FAT32 gotowa, host_error=0, fs_error=0 i prawidłowy rozmiar. Brak automatycznego formatowania.
- Następnie „Nagraj AVI”; nagrywanie w osobnym zadaniu, niezależne od przeglądarki. Do 5 FPS, segmenty ok. 30 s, 640×480 MJPEG bez audio.
- „Zatrzymaj zapis”, poczekaj na Zatrzymano i wyłącz zasilanie przed wyjęciem karty. Sprawdź PC000001.AVI w VLC. Nie wyjmuj karty podczas pracy.
- Pliki TMP są nieukończone. Nigdy nie nadpisujemy istniejących nazw. Brak nagrywania w pętli, brak automatycznego kasowania. Po błędzie zapisu zadanie kończy się.
- Na razie wyłączne użycie kamery: nie ma jednoczesnego SD + HTTP. Nie używać poleceń GPIO/I2C w trakcie nagrywania.
- Błędy i licznik dostępne w /sd-status.json oraz panelu. Kod host_error: 1 cmd, 2 odpowiedź, 3 timeout, 4 CRC, 5 karta/status, 6 zakres, 7 weryfikacja zapisu, 8 busy. CMD i IRQ pomagają w diagnostyce.
- Kod opiera się na publicznej mapie rejestrów SDK BK7252, FatFs ChaN (przypięty commit ab992fc), natywny host 0x00802D00, P14–19, 4 linie. Wymaga potwierdzenia na PCB. Każdy zapisany sektor jest odczytywany do weryfikacji. Nie gwarantuje to ochrony przed uszkodzeniem danych na nieprzetestowanym sprzęcie.
- Strumień HTTP: log aktywności co minutę, powód zamknięcia, ponowienie podglądu po braku postępu. Nie jest to dowód usunięcia usterki po godzinie. VLC nadal jest samodzielnym klientem.
- FatFs w konfiguracji bez mkfs, exFAT i LFN. Brak audio. Ustawienia w RAM.
- Build CI + CRC nie zastępują testu fizycznego.

Źródła mapy rejestrów: https://github.com/szymor/rtt_bk7252_sdk/tree/master/beken378/driver/sdcard
FatFs: https://github.com/abbrev/fatfs

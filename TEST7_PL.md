# TEST 7 — Stability 120 MHz
- CPU 120 MHz DPLL, AHB 60 MHz; porównać z TEST6 160 MHz. Bez zmian JPEG, RF, napięcia i SD.
- UART: [T7 boot] etapy 1–13 (inicjalizacja zegara, scheduler, sieć, RF, HTTP), surowe charge/retention/clock/wdt odczytane na wejściu do aplikacji, po oryginalnym bootloaderze. Nie jest to pewna identyfikacja przyczyny resetu; bootloader mógł zmienić rejestry.
- Watchdog 8 s zamiast 2 s, stos 256 słów zamiast 48. Main-service heartbeat: po 180 s bez postępu i bez aktywnego SD job zadanie przestaje odświeżać WDT. Nie gwarantuje wykrycia zawieszenia Wi-Fi/HTTP ani bezpiecznego resetu wszystkich podsystemów. Ochrona SD dotyczy wyłącznie celowego resetu z nowego monitoringu.
- WWW /health.json: etapy, surowe rejestry, wiek heartbeat. Dotychczasowa ręczna diagnostyka ADC i DPLL pozostaje. Bez automatycznego ADC i bez awaryjnego przełączenia DPLL/DCO, gdyż nie potwierdzono bezpiecznej procedury podczas utraty zegara.
- Nie zmieniać bootloadera. Przed długim testem odłączyć kartę SD, wentylator zasilić osobno, włączyć log PuTTY. TEST6 pracował około 15 min przed bootloopem; przyczyna nieznana. Test 7 wymaga próby fizycznej.

# TEST 6 — 160 MHz i tryby pracy
- Zegar CPU 160 MHz (DPLL 480/3), AHB 80 MHz zamiast DCO 180/AHB 90. Bez dynamicznej zmiany zegara, bez potwierdzonego throttlingu.
- Telnet/UART: standby, wake, shutdown (alias poweroff), sleep 600 (1–86400 s), power_status. WWW: te same tryby i /power.json.
- Standby: nowe sesje HTTP/SD odrzucane; właściciel sesji kończy DMA/JPEG, wyłącza matrycę, a zapis SD zamyka plik i odmontowuje kartę. Nie wywołujemy camera_stop z obcego zadania.
- Sleep: czasowy standby. Odliczanie od końca sesji i SD; automatycznie pozwala na nową sesję, nie wznawia zapisu i nie zmusza VLC do ponownego połączenia.
- Shutdown: bezpieczne zatrzymanie do odłączenia USB, nie odłącza zasilania. Poczekać na brak draining i sprawdzić SD (błędy zapisu nadal możliwe). Wake dostępny. Brak deep sleep: upstream nie implementuje oszczędzania energii Wi-Fi.
- Utrzymano obrót 180, diagnostykę, TEST4 SD (eksperymentalny, pusta karta), bez audio.
- Niepotwierdzony sprzętowo. Wentylator pozostaje do testów. Nie zakładamy usunięcia przyczyny rozłączania. Porównać FPS, ADC i stabilność przy tym samym świetle i chłodzeniu.

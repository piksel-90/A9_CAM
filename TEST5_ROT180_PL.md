# TEST 5 ROT180

Zastępuje opcję Lustro obrotem 180° w rejestrze OV7691 0x0C: 0x16 (0°) i 0xD6 (180°, bity 7 i 6). Wartości na podstawie dokumentacji pokrewnego OV7690; wymagają próby sprzętowej OV7691. Ta sama konfiguracja dla HTTP MJPEG i SD AVI, także po wznowieniu kamery. POST /camera-tune: czwarta flaga oznacza teraz obrót zamiast lustra; GET /camera-stats.json: rotate180 zamiast mirror. Zmiana stosowana od kolejnej sesji, ustawienie w RAM, domyślnie 0°. Nie zmieniono częstotliwości CPU, diagnostyki, ani sterownika SD. Nie jest to poprawka awarii termicznej.

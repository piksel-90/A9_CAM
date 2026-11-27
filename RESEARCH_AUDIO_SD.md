# Audio i microSD (badania)

Audio ADC 0x00802B00, FIFO 0x00802B44. SDK: https://github.com/szymor/rtt_bk7252_sdk/blob/master/beken378/driver/audio/audio_adc.c . Najpierw PCM 8 kHz mono i osobny DMA; weryfikacja toru analogowego.

SD host 0x00802D00, niezależny od SDIO 0x00801000. SDK: https://github.com/szymor/rtt_bk7252_sdk/blob/master/beken378/driver/sdcard/sdcard.c . Potwierdzić połączenia PCB, odczyt sektorów, FAT32 read-only, potem zapis na pustej karcie. Docelowo MJPEG AVI z audio. Sprawdzić licencję SDK. Nie ma jeszcze gotowych sterowników audio/SD.

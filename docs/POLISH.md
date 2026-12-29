# Konfiguracja Hectora

1. Sprawdź oznaczenie płytki: **CrowPanel Advanced 7 ESP32-P4 V2.0**. Wersja 0.2.0 jest rozwojowa. Przed wgraniem zrób kopię firmware producenta.
2. Użyj tego samego LocalAI co w projektach S3 i kamery. W ustawieniach wpisz Wi-Fi, adres IPv4 serwera i port oraz identyfikatory modeli STT, TTS, czatu i obrazu. Domyślny głos to `alba` dla języka angielskiego; polski wymaga pasującego modelu i głosu. Włącz Polish STT / replies, jeśli chcesz mówić po polsku.
3. Talk rozpoczyna pięciosekundowe nagranie. Opcję Wake phrase możesz włączyć i zmienić domyślne `Hey Hector`. Po włączeniu krótkie fragmenty z wykrytym dźwiękiem są wysyłane do lokalnego STT; nie jest to lokalny model WakeNet. Fraza powinna być wypowiedziana oddzielnie. Podczas muzyki, TTS i konfiguracji mikrofon nie wybudza asystenta. Kliknięcie Talk w trakcie muzyki zatrzymuje odtwarzanie.
4. Użyj [companion](COMPANION.md) dla muzyki z QNAP, zdjęć, zegara oraz dashboardu. Uwierzytelnij udział SMB na komputerze przy pomocy dedykowanego użytkownika tylko do odczytu. Nie wpisuj hasła administratora NAS do firmware. Playlisty muszą mieć format M3U/M3U8; nie są pobierane z prywatnej bazy Qmusic.
5. Ustaw adres IP stacji pogodowej. Aktualny kod stacji udostępnia `/api/status` bez logowania. Nie używaj tokenu administratora, jeśli odczyt tego nie wymaga. Opcjonalne pola Basic/Bearer są dostępne dla innej konfiguracji.
6. FAT32 microSD: skopiuj pliki WAV PCM16 do katalogu `/music` i włóż kartę przed włączeniem. Zmień źródło w bibliotece na microSD. Odtwarzanie WAV nie wymaga serwera. Nie wyjmuj karty przy włączonym panelu.

Przykłady: `ustaw głośność na 40`, `ustaw jasność na 60`, `która godzina`, `pokaż pogodę`, `pokaż dashboard`, `pokaż zdjęcie góry`, `włącz muzykę`, `włącz playlistę wieczór`, `tak`, `nie`, `wznów muzykę`, `następny utwór`, `ustaw minutnik na 5 minut`. Polecenia są rozpoznawane przez ograniczony parser, więc dowolne parafrazy mogą trafić do zwykłego czatu zamiast wykonać akcję.

Zegar korzysta z czasu companion, a ustawienia domyślnej strefy to CET/CEST. Minutnik działa monotonicznie i pokazuje upływ czasu; w tej wersji nie przerywa muzyki i nie ma gwarantowanego alarmu dźwiękowego. Stację i companion dodaj na zaufanym LAN, bez publicznych przekierowań portów.

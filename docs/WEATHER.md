# Weather setup

Hector can show current conditions and a 24-hour forecast without LocalAI and without any weather API key, token, username or password. Only Wi-Fi and a location are required.

## Internet weather

Open **Weather > Location** or **Settings** and enter:

- a city or postal code,
- an optional two-letter country code, such as `PL`.

Hector resolves the location with Open-Meteo geocoding and downloads current conditions plus a 24-hour forecast over HTTPS. It displays temperature, apparent temperature, humidity, pressure, wind, a condition illustration and eight three-hour forecast tiles with precipitation probability. The selected location is sent to Open-Meteo. Wi-Fi credentials and LocalAI settings are not sent.

## Optional local weather station

Enter only the station's private IPv4 address. Hector requests the anonymous, read-only endpoint:

```text
http://STATION_IP/api/status
```

The supplied ESP32 E-Paper Weather Station already exposes this endpoint. Hector uses its current weather and forecast but intentionally omits greenhouse and other physical sensor readings from this screen. It does not send administrative requests and does not need the station web-panel password.

Source selection:

- A valid, recent station response with forecast data is preferred.
- If the station is unavailable, stale or incomplete, Hector automatically uses Open-Meteo for the configured location.
- If both sources fail, Hector shows the last in-memory data as stale or an unavailable screen. It does not invent values.

Weather refreshes approximately every 15 minutes while its view is active, with a shorter retry after a failure. Time is synchronized through the optional companion or public NTP because HTTPS and stale-data checks require a valid clock.

Data source: [Open-Meteo weather forecast](https://open-meteo.com/en/docs) and [geocoding](https://open-meteo.com/en/docs/geocoding-api).

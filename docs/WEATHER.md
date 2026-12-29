# Weather

Hector can show current outdoor conditions and a 24-hour forecast without LocalAI or the companion service. The view deliberately ignores indoor, greenhouse and other sensor readings.

## Internet weather

1. Connect the panel to Wi-Fi in Settings. Leave the LocalAI host empty if you only need weather and other non-AI functions.
2. Tap **Weather > Location**. Enter a city or postal code (ASCII spelling is easiest on the on-screen keyboard), and optionally a two-letter ISO country code. Default: `Poznan` / `PL`, matching the weather-station project's default. For example `Berlin` / `DE` or `London` / `GB`. If names are ambiguous, narrow the query by region or country.
3. Clear **Weather station IPv4** to use Internet weather exclusively. Save; the panel resolves the first matching location and displays its returned name and country. If the result is wrong, refine the city/postal code.

Hector requests the location's current model conditions and hourly forecast from Open-Meteo over HTTPS with the ESP-IDF certificate bundle. It shows temperature, a colored conditions icon, pressure, humidity, wind, apparent temperature, and eight 3-hour forecast tiles with hourly precipitation probability. This is model weather, not measurement by a physical local sensor. Public API usage is subject to Open-Meteo's non-commercial usage terms; attribution is shown on-screen. The city/coordinates are sent to the public provider. Wi-Fi credentials, LocalAI configuration and station credentials are not sent. TLS requires a synchronized clock; the panel uses the optional local companion clock or `pool.ntp.org` (UDP 123).

## Optional station

Enter the station's private IPv4 in Settings. The supplied E-Paper Weather Station implementation registers `GET /api/status` and returns `weather.valid`, `city`, `kind`, `temperatureC`, `pressureHpa`, `aqiValid`, `aqi`, `updatedAt`, and `forecast[]` containing `valid`, `hour`, `temperatureC`, `precipitationValid`, and `precipitation`. It also exposes `local` and `remote`; Hector does not display them. The station endpoint is read-only and does not require the station admin password. Leave authentication fields blank for this implementation.

Source selection:

- If a station address is configured and the reported weather is valid with at least one valid forecast point, prefer its data. A timestamp older than two hours (when the panel clock is known) is stale; an invalid or absent timestamp is also stale.
- If the station is inaccessible, stale or incomplete, use the configured Internet city. The source label identifies the fallback. The selected fallback location can differ from the station location.
- If both fail, the panel can display the last available weather (RAM only) for the same configuration, explicitly marked `STALE`, or an unavailable screen with a Location shortcut. No fabricated numbers.

Weather loads after network connection. While the weather view is active, it refreshes approximately every 15 minutes, with a two-minute retry after failure. Manual taps can reuse successful data for up to one minute. Current values and station time may be unavailable, and missing values are shown as dashes or omitted. Local-only networks can use station mode without a public API, although without synchronized time the station's report age cannot be determined precisely.

The Wi-Fi and AI settings are preserved during a compatible app-only firmware update. Version 0.2.1 migrates v1/v2 settings and appends the new city/country fields.

Data source: [Open-Meteo weather forecast](https://open-meteo.com/en/docs) and [geocoding](https://open-meteo.com/en/docs/geocoding-api).

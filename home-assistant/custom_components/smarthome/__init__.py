"""The Smart Home integration: the shutters and lights of a Smart Home account."""

import contextlib

from homeassistant.const import CONF_URL, Platform
from homeassistant.core import HomeAssistant, callback
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from .api import SmartHomeClient, SmartHomeError
from .const import CONF_REFRESH_TOKEN
from .coordinator import SmartHomeConfigEntry, SmartHomeCoordinator

PLATFORMS = [Platform.COVER, Platform.LIGHT]


async def async_setup_entry(hass: HomeAssistant, entry: SmartHomeConfigEntry) -> bool:
    """Read the devices of the account and follow their changes."""

    @callback
    def save(refresh_token: str) -> None:
        hass.config_entries.async_update_entry(entry, data={**entry.data, CONF_REFRESH_TOKEN: refresh_token})

    client = SmartHomeClient(async_get_clientsession(hass), entry.data[CONF_URL], entry.data[CONF_REFRESH_TOKEN], save)
    coordinator = SmartHomeCoordinator(hass, entry, client)
    await coordinator.async_config_entry_first_refresh()
    entry.runtime_data = coordinator
    await hass.config_entries.async_forward_entry_setups(entry, PLATFORMS)
    entry.async_create_background_task(hass, coordinator.async_listen(), "smarthome live updates")
    return True


async def async_unload_entry(hass: HomeAssistant, entry: SmartHomeConfigEntry) -> bool:
    """Stop. The live connection ends with the entry's background tasks."""
    return await hass.config_entries.async_unload_platforms(entry, PLATFORMS)


async def async_remove_entry(hass: HomeAssistant, entry: SmartHomeConfigEntry) -> None:
    """Sign out, so that the stored token is worth nothing any more."""
    client = SmartHomeClient(async_get_clientsession(hass), entry.data[CONF_URL], entry.data[CONF_REFRESH_TOKEN])
    with contextlib.suppress(SmartHomeError):
        await client.async_logout()

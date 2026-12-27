"""Keeps the devices of the account up to date over one live connection."""

import asyncio
from dataclasses import replace
import logging
import random
from typing import Any, override

from homeassistant.config_entries import ConfigEntry
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import ConfigEntryAuthFailed
from homeassistant.helpers import device_registry as dr
from homeassistant.helpers.update_coordinator import DataUpdateCoordinator, UpdateFailed

from .api import Device, SmartHomeAuthError, SmartHomeClient, SmartHomeError, parse_channels
from .const import DOMAIN

_LOGGER = logging.getLogger(__name__)
MAX_WAIT_S = 30

type SmartHomeConfigEntry = ConfigEntry[SmartHomeCoordinator]


class SmartHomeCoordinator(DataUpdateCoordinator[dict[str, Device]]):
    """All devices of the account, by ID. The server reports every change."""

    config_entry: SmartHomeConfigEntry

    def __init__(self, hass: HomeAssistant, entry: SmartHomeConfigEntry, client: SmartHomeClient) -> None:
        """No update interval: nothing is polled."""
        super().__init__(hass, _LOGGER, config_entry=entry, name=DOMAIN)
        self.client = client
        self._attempt = 0

    @override
    async def _async_update_data(self) -> dict[str, Device]:
        try:
            return await self._async_read()
        except SmartHomeAuthError as err:
            raise ConfigEntryAuthFailed(translation_domain=DOMAIN, translation_key="signed_out") from err
        except SmartHomeError as err:
            raise UpdateFailed(translation_domain=DOMAIN, translation_key="cannot_connect") from err

    async def _async_read(self) -> dict[str, Device]:
        """Read all devices. Forget those that left the account; follow new names and firmware."""
        devices = await self.client.async_devices()
        registry = dr.async_get(self.hass)
        for known in dr.async_entries_for_config_entry(registry, self.config_entry.entry_id):
            device = next(
                (devices[key] for domain, key in known.identifiers if domain == DOMAIN and key in devices), None
            )
            if device is None:
                registry.async_remove_device(known.id)
            else:
                # The entities describe their device only once, when they are added.
                # A name that the user gave it in Home Assistant is kept and still wins.
                registry.async_update_device(known.id, name=device.name, sw_version=device.firmware or None)
        return devices

    async def async_listen(self) -> None:
        """Follow the server until the entry is unloaded or the sign-in ends."""
        while True:
            try:
                await self.client.async_listen(self._async_handle)
            except SmartHomeAuthError as err:
                self.async_set_update_error(err)
                self.config_entry.async_start_reauth(self.hass)
                return
            except SmartHomeError as err:
                self.async_set_update_error(err)
            # 1 s, 2 s, 4 s ... 30 s, not all homes at the same moment.
            await asyncio.sleep(min(MAX_WAIT_S, 2**self._attempt) * random.uniform(0.75, 1))
            self._attempt = min(self._attempt + 1, 5)

    async def _async_handle(self, message: dict[str, Any]) -> None:
        match message.get("type"):
            case "ready" | "changed":
                # Updates that arrive meanwhile wait in the connection, so none is
                # missed and none is overwritten by an older list.
                self.async_set_updated_data(await self._async_read())
                self._attempt = 0
            case "state":
                device_id = message.get("deviceId")
                if not isinstance(device_id, str) or not (device := self.data.get(device_id)):
                    return
                channels = parse_channels(message.get("state"))
                updated = replace(
                    device,
                    online=message.get("online") is True,
                    channels=device.channels if channels is None else channels,
                )
                self.async_set_updated_data({**self.data, device_id: updated})

"""The lights: a relay that is on or off."""

from typing import Any, override

from homeassistant.components.light import ColorMode, LightEntity
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from .api import Light
from .coordinator import SmartHomeConfigEntry, SmartHomeCoordinator
from .entity import SmartHomeEntity, add_channels

PARALLEL_UPDATES = 0


async def async_setup_entry(
    hass: HomeAssistant, entry: SmartHomeConfigEntry, async_add_entities: AddConfigEntryEntitiesCallback
) -> None:
    """Add the lights, also those that appear later."""
    add_channels(entry, async_add_entities, SmartHomeLight)


class SmartHomeLight(SmartHomeEntity[Light], LightEntity):
    """One light."""

    kind = Light
    _attr_color_mode = ColorMode.ONOFF

    def __init__(self, coordinator: SmartHomeCoordinator, device_id: str, channel: int) -> None:
        """Connect the entity to one light of a controller."""
        super().__init__(coordinator, device_id, channel)
        # The ID of a shutter has no kind in it, so a light says that it is one.
        self._attr_unique_id = f"{device_id}_light_{channel}"
        self._attr_supported_color_modes = {ColorMode.ONOFF}

    @override
    def _show(self, channel: Light) -> None:
        self._attr_is_on = channel.on

    @override
    async def async_turn_on(self, **kwargs: Any) -> None:
        """Switch on."""
        await self._async_command("on")

    @override
    async def async_turn_off(self, **kwargs: Any) -> None:
        """Switch off."""
        await self._async_command("off")

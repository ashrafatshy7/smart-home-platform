"""The shutters."""

from typing import Any, override

from homeassistant.components.cover import ATTR_POSITION, CoverDeviceClass, CoverEntity, CoverEntityFeature
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from .api import Shutter
from .coordinator import SmartHomeConfigEntry, SmartHomeCoordinator
from .entity import SmartHomeEntity, add_channels

PARALLEL_UPDATES = 0


async def async_setup_entry(
    hass: HomeAssistant, entry: SmartHomeConfigEntry, async_add_entities: AddConfigEntryEntitiesCallback
) -> None:
    """Add the shutters, also those that appear later."""
    add_channels(entry, async_add_entities, SmartHomeShutter)


class SmartHomeShutter(SmartHomeEntity[Shutter], CoverEntity):
    """One shutter."""

    kind = Shutter
    _attr_device_class = CoverDeviceClass.SHUTTER
    _attr_supported_features = (
        CoverEntityFeature.OPEN | CoverEntityFeature.CLOSE | CoverEntityFeature.STOP | CoverEntityFeature.SET_POSITION
    )

    def __init__(self, coordinator: SmartHomeCoordinator, device_id: str, channel: int) -> None:
        """Connect the entity to one shutter of a controller."""
        super().__init__(coordinator, device_id, channel)
        self._attr_unique_id = f"{device_id}_{channel}"

    @override
    def _show(self, channel: Shutter) -> None:
        # Unknown after a power cut, until the shutter has run to an end once.
        self._attr_current_cover_position = channel.position
        self._attr_is_closed = None if channel.position is None else channel.position == 0
        self._attr_is_opening = channel.motion == "opening"
        self._attr_is_closing = channel.motion == "closing"

    @override
    async def async_open_cover(self, **kwargs: Any) -> None:
        """Open completely."""
        await self._async_command("open")

    @override
    async def async_close_cover(self, **kwargs: Any) -> None:
        """Close completely."""
        await self._async_command("close")

    @override
    async def async_stop_cover(self, **kwargs: Any) -> None:
        """Stop where it is."""
        await self._async_command("stop")

    @override
    async def async_set_cover_position(self, **kwargs: Any) -> None:
        """Go to a position."""
        await self._async_command("position", kwargs[ATTR_POSITION])

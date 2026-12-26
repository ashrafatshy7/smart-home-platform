"""The shutters."""

from typing import Any, override

from homeassistant.components.cover import ATTR_POSITION, CoverDeviceClass, CoverEntity, CoverEntityFeature
from homeassistant.core import HomeAssistant, callback
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from .api import SmartHomeApiError, SmartHomeAuthError, SmartHomeError
from .const import DOMAIN
from .coordinator import SmartHomeConfigEntry, SmartHomeCoordinator

PARALLEL_UPDATES = 0


async def async_setup_entry(
    hass: HomeAssistant, entry: SmartHomeConfigEntry, async_add_entities: AddConfigEntryEntitiesCallback
) -> None:
    """Add the shutters, also those of controllers that join the account later."""
    coordinator = entry.runtime_data
    known: set[tuple[str, int]] = set()

    @callback
    def add_new() -> None:
        known.intersection_update({k for k in known if k[0] in coordinator.data})
        new = {(d.id, channel) for d in coordinator.data.values() for channel in d.shutters} - known
        known.update(new)
        async_add_entities(SmartHomeShutter(coordinator, *key) for key in sorted(new))

    add_new()
    entry.async_on_unload(coordinator.async_add_listener(add_new))


class SmartHomeShutter(CoordinatorEntity[SmartHomeCoordinator], CoverEntity):
    """One shutter."""

    _attr_has_entity_name = True
    _attr_device_class = CoverDeviceClass.SHUTTER
    _attr_supported_features = (
        CoverEntityFeature.OPEN | CoverEntityFeature.CLOSE | CoverEntityFeature.STOP | CoverEntityFeature.SET_POSITION
    )

    def __init__(self, coordinator: SmartHomeCoordinator, device_id: str, channel: int) -> None:
        """Connect the entity to one channel of a controller."""
        super().__init__(coordinator)
        self._device_id = device_id
        self._channel = channel
        device = coordinator.data[device_id]
        self._attr_unique_id = f"{device_id}_{channel}"
        self._attr_device_info = DeviceInfo(
            identifiers={(DOMAIN, device_id)},
            name=device.name,
            manufacturer="Smart Home",
            serial_number=device_id,
            sw_version=device.firmware or None,
        )
        self._read()

    def _read(self) -> None:
        device = self.coordinator.data.get(self._device_id)
        shutter = device.shutters.get(self._channel) if device else None
        self._attr_available = bool(device and device.online and shutter)
        if not shutter:
            return
        self._attr_name = shutter.name
        # Unknown after a power cut, until the shutter has run to an end once.
        self._attr_current_cover_position = shutter.position
        self._attr_is_closed = None if shutter.position is None else shutter.position == 0
        self._attr_is_opening = shutter.motion == "opening"
        self._attr_is_closing = shutter.motion == "closing"

    @callback
    @override
    def _handle_coordinator_update(self) -> None:
        self._read()
        super()._handle_coordinator_update()

    @property
    @override
    def available(self) -> bool:
        """Both the server and the controller must be reachable."""
        return super().available and self._attr_available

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

    async def _async_command(self, action: str, position: int | None = None) -> None:
        try:
            await self.coordinator.client.async_command(self._device_id, self._channel, action, position)
        except SmartHomeError as err:
            match err:
                case SmartHomeAuthError():
                    self.coordinator.config_entry.async_start_reauth(self.hass)
                    key = "signed_out"
                case SmartHomeApiError(code="device_offline"):
                    key = "device_offline"
                case SmartHomeApiError():
                    key = "command_refused"
                case _:
                    key = "cannot_connect"
            raise HomeAssistantError(translation_domain=DOMAIN, translation_key=key) from err

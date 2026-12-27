"""What shutters and lights have in common: one channel of a controller."""

from typing import override

from homeassistant.core import callback
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from .api import Channel, SmartHomeApiError, SmartHomeAuthError, SmartHomeError
from .const import DOMAIN
from .coordinator import SmartHomeConfigEntry, SmartHomeCoordinator


class SmartHomeEntity[ChannelT: Channel](CoordinatorEntity[SmartHomeCoordinator]):
    """One channel. The platform says of which kind, and what it shows of it."""

    kind: type[ChannelT]
    _attr_has_entity_name = True

    def __init__(self, coordinator: SmartHomeCoordinator, device_id: str, channel: int) -> None:
        """Connect the entity to one channel of a controller."""
        super().__init__(coordinator)
        self._device_id = device_id
        self._channel = channel
        device = coordinator.data[device_id]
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
        channel = device.channels.get(self._channel) if device else None
        if not isinstance(channel, self.kind):
            # Gone, or the number now belongs to a channel of the other kind.
            channel = None
        self._attr_available = bool(device and device.online and channel)
        if not channel:
            return
        self._attr_name = channel.name
        self._show(channel)

    def _show(self, channel: ChannelT) -> None:
        """Take over the state of the channel."""
        raise NotImplementedError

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


@callback
def add_channels(
    entry: SmartHomeConfigEntry, async_add_entities: AddConfigEntryEntitiesCallback, entity: type[SmartHomeEntity]
) -> None:
    """Add all channels of one kind, also those that a controller gets later and those of new controllers."""
    coordinator = entry.runtime_data
    known: set[tuple[str, int]] = set()

    @callback
    def add_new() -> None:
        known.intersection_update({k for k in known if k[0] in coordinator.data})
        # In the order in which the controller reports them, never by number.
        new = [
            (device.id, number)
            for device in coordinator.data.values()
            for number, channel in device.channels.items()
            if isinstance(channel, entity.kind) and (device.id, number) not in known
        ]
        known.update(new)
        async_add_entities(entity(coordinator, *key) for key in new)

    add_new()
    entry.async_on_unload(coordinator.async_add_listener(add_new))

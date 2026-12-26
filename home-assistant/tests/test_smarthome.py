"""The whole integration in a real Home Assistant, against the stand-in server."""

from collections.abc import Awaitable, Callable
from typing import Any

from homeassistant.config_entries import SOURCE_REAUTH, SOURCE_USER, ConfigEntry, ConfigEntryState
from homeassistant.const import STATE_UNAVAILABLE, STATE_UNKNOWN
from homeassistant.core import HomeAssistant
from homeassistant.data_entry_flow import FlowResultType
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers import device_registry as dr
import pytest

from custom_components.smarthome.api import InvalidServerError, server_address
from custom_components.smarthome.const import CONF_REFRESH_TOKEN, DOMAIN

from .conftest import DEVICE, EMAIL, PASSWORD, FakeServer, channel, device, eventually

ONE = "cover.living_room_shutter_1"
TWO = "cover.living_room_shutter_2"
ADDRESS = "https://server.example"

type SignIn = Callable[..., Awaitable[dict[str, Any]]]


@pytest.fixture
def sign_in(hass: HomeAssistant, server: FakeServer, monkeypatch: pytest.MonkeyPatch) -> SignIn:
    """Fill in the form. The stand-in has no https, so its address replaces the one entered."""
    monkeypatch.setattr("custom_components.smarthome.config_flow.server_address", lambda text: server.url)

    async def run(password: str = PASSWORD, email: str = EMAIL) -> dict[str, Any]:
        form = await hass.config_entries.flow.async_init(DOMAIN, context={"source": SOURCE_USER})
        assert form["type"] is FlowResultType.FORM
        result = await hass.config_entries.flow.async_configure(
            form["flow_id"], {"email": email, "password": password, "url": ADDRESS}
        )
        await hass.async_block_till_done()
        return result

    return run


@pytest.fixture
async def entry(hass: HomeAssistant, server: FakeServer, sign_in: SignIn) -> ConfigEntry:
    """A signed-in account that follows the server."""
    result = await sign_in()
    assert result["type"] is FlowResultType.CREATE_ENTRY
    await eventually(lambda: server.live)
    return result["result"]


def state(hass: HomeAssistant, entity_id: str) -> str | None:
    """Return the state, or None when there is no such entity."""
    found = hass.states.get(entity_id)
    return found.state if found else None


async def call(hass: HomeAssistant, service: str, entity_id: str = ONE, **data: Any) -> None:
    """Use an action of the shutters."""
    await hass.services.async_call("cover", service, {"entity_id": entity_id, **data}, blocking=True)


# ---- signing in


async def test_sign_in_adds_all_shutters(hass: HomeAssistant, entry: ConfigEntry) -> None:
    """E-mail and password are enough to get every shutter."""
    assert entry.title == EMAIL
    assert entry.unique_id == "account-1"
    assert state(hass, ONE) == "open"
    assert hass.states.get(ONE).attributes["current_position"] == 100
    assert hass.states.get(TWO).attributes["current_position"] == 40


async def test_no_secret_is_kept_or_logged(
    hass: HomeAssistant, server: FakeServer, entry: ConfigEntry, caplog: pytest.LogCaptureFixture
) -> None:
    """The password is not stored, and neither it nor a token is in the log."""
    assert set(entry.data) == {"url", "email", CONF_REFRESH_TOKEN}
    assert PASSWORD not in str(entry.as_dict())
    server.command_error = (409, "device_offline")
    with pytest.raises(HomeAssistantError):
        await call(hass, "open_cover")
    await server.end_session()
    await eventually(lambda: hass.config_entries.flow.async_progress())
    assert "custom_components.smarthome" in caplog.text
    for secret in (PASSWORD, *server.issued):
        assert secret not in caplog.text


async def test_wrong_password(server: FakeServer, sign_in: SignIn) -> None:
    """Nothing is created, and the form does not send the password back."""
    result = await sign_in("wrong")
    assert result["errors"] == {"base": "invalid_auth"}
    suggested = {str(k): (k.description or {}).get("suggested_value") for k in result["data_schema"].schema}
    assert suggested == {"email": EMAIL, "password": None, "url": ADDRESS}


async def test_server_down(server: FakeServer, sign_in: SignIn) -> None:
    """A page of a proxy is not an answer of the server."""
    server.down = True
    assert (await sign_in())["errors"] == {"base": "cannot_connect"}


async def test_address_must_be_https(hass: HomeAssistant) -> None:
    """The form refuses an address without encryption."""
    form = await hass.config_entries.flow.async_init(DOMAIN, context={"source": SOURCE_USER})
    result = await hass.config_entries.flow.async_configure(
        form["flow_id"], {"email": EMAIL, "password": PASSWORD, "url": "http://server.example"}
    )
    assert result["errors"] == {"url": "invalid_url"}


@pytest.mark.parametrize(
    "text",
    [
        "",
        "server.example",
        "http://server.example",
        "https://",
        "https://u:p@server.example",
        "https://server.example/?a=1",
        "https://server.example:port",
    ],
)
def test_bad_addresses(text: str) -> None:
    """Only a plain https address is one."""
    with pytest.raises(InvalidServerError):
        server_address(text)


def test_good_addresses() -> None:
    """A path is allowed, and a slash at the end does not matter."""
    assert server_address(" https://server.example/ ") == "https://server.example"
    assert server_address("https://server.example:8443/home/") == "https://server.example:8443/home"


async def test_same_account_twice(server: FakeServer, entry: ConfigEntry, sign_in: SignIn) -> None:
    """The second sign-in is ended again on the server."""
    result = await sign_in()
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == "already_configured"
    assert (server.logins, server.logouts) == (2, 1)


# ---- live updates


async def test_changes_arrive(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """Movement, position, and a position nobody knows."""

    async def report(**what: Any) -> None:
        await server.send(
            {
                "type": "state",
                "deviceId": DEVICE,
                "online": True,
                "state": {"channels": [channel(1, **what), channel(2)]},
            }
        )

    await report(position=60, motion="closing")
    await eventually(lambda: state(hass, ONE) == "closing")
    await report(position=0)
    await eventually(lambda: state(hass, ONE) == "closed")
    await report(position=50, positionKnown=False)
    await eventually(lambda: state(hass, ONE) == STATE_UNKNOWN)
    assert hass.states.get(ONE).attributes.get("current_position") is None


async def test_nonsense_is_ignored(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """Unexpected messages change nothing and end nothing."""
    for message in (
        {"type": "ping"},
        {"type": "state", "deviceId": "C6-FFFFFFFF", "online": True, "state": None},
        {"type": "state", "deviceId": 5},
        {
            "type": "state",
            "deviceId": DEVICE,
            "online": True,
            "state": {"channels": [None, {"ch": "1"}, {"ch": 1, "position": "x"}]},
        },
    ):
        await server.send(message)
    await eventually(lambda: state(hass, ONE) == STATE_UNKNOWN)  # the last one: position not understood
    assert len(server.live) == 1


async def test_controller_offline(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """A controller without a connection cannot be used."""
    await server.send({"type": "state", "deviceId": DEVICE, "online": False, "state": None})
    await eventually(lambda: state(hass, ONE) == STATE_UNAVAILABLE)
    await server.send({"type": "state", "deviceId": DEVICE, "online": True, "state": None})
    await eventually(lambda: state(hass, ONE) == "open")


async def test_devices_join_and_leave(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """The app adds and removes controllers; Home Assistant follows, also when one comes back."""
    registry = dr.async_get(hass)
    bedroom = device("C6-0000000B", name="Bedroom")
    for _ in range(2):
        server.devices.append(bedroom)
        await server.send({"type": "changed"})
        await eventually(lambda: state(hass, "cover.bedroom_shutter_1") == "open")
        server.devices.remove(bedroom)
        await server.send({"type": "changed"})
        await eventually(lambda: state(hass, "cover.bedroom_shutter_1") is None)
        (left,) = dr.async_entries_for_config_entry(registry, entry.entry_id)
        assert left.identifiers == {(DOMAIN, DEVICE)}
    assert state(hass, ONE) == "open"


async def test_new_name_and_firmware(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """A rename in the app and a firmware update show without a restart. The user's own name stays."""
    registry = dr.async_get(hass)

    def shown() -> dr.DeviceEntry:
        (found,) = dr.async_entries_for_config_entry(registry, entry.entry_id)
        return found

    before = shown()
    assert (before.name, before.sw_version) == ("Living room", "3.3.0")
    server.devices = [device(name="Living room 2", firmware="3.4.0")]
    await server.send({"type": "changed"})
    await eventually(lambda: shown().sw_version == "3.4.0")
    assert (shown().id, shown().name) == (before.id, "Living room 2")
    await hass.async_block_till_done()
    assert hass.states.get(ONE).name == "Living room 2 Shutter 1"  # the entity ID stays

    registry.async_update_device(before.id, name_by_user="Salon")
    server.devices = [device(name="Living room 3", firmware="3.4.1")]
    await server.send({"type": "changed"})
    await eventually(lambda: shown().sw_version == "3.4.1")
    assert (shown().name_by_user, shown().name) == ("Salon", "Living room 3")


async def test_server_restarts(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """Unavailable while it is down; afterwards everything is read again."""
    server.down = True
    await server.close_live()
    await eventually(lambda: state(hass, ONE) == STATE_UNAVAILABLE)
    server.devices = [device(state={"channels": [channel(1, 0), channel(2)]})]
    server.down = False
    await eventually(lambda: state(hass, ONE) == "closed")


# ---- commands


@pytest.mark.parametrize(
    ("service", "data", "sent"),
    [
        ("open_cover", {}, {"channel": 1, "action": "open"}),
        ("close_cover", {}, {"channel": 1, "action": "close"}),
        ("stop_cover", {}, {"channel": 1, "action": "stop"}),
        ("set_cover_position", {"position": 0}, {"channel": 1, "action": "position", "position": 0}),
    ],
)
async def test_commands(
    hass: HomeAssistant,
    server: FakeServer,
    entry: ConfigEntry,
    service: str,
    data: dict[str, Any],
    sent: dict[str, Any],
) -> None:
    """Every action reaches the right shutter, once."""
    await call(hass, service, **data)
    assert server.commands == [(DEVICE, sent)]


@pytest.mark.parametrize(
    ("answer", "key"),
    [
        ((409, "device_offline"), "device_offline"),
        ((429, "too_many_requests"), "command_refused"),
        ((500, "internal"), "cannot_connect"),
    ],
)
async def test_command_fails(
    hass: HomeAssistant, server: FakeServer, entry: ConfigEntry, answer: tuple[int, str], key: str
) -> None:
    """The user is told why."""
    server.command_error = answer
    with pytest.raises(HomeAssistantError) as error:
        await call(hass, "open_cover")
    assert error.value.translation_key == key


# ---- the sign-in over time


async def test_token_ends(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """After 15 minutes a new one is fetched and stored. Nobody notices."""
    seen: list[str] = []
    hass.bus.async_listen("state_changed", lambda e: seen.append(e.data["new_state"].state))
    before = entry.data[CONF_REFRESH_TOKEN]
    server.access.clear()
    await server.close_live(4401)
    await eventually(lambda: not server.live)
    await eventually(lambda: server.live)
    assert entry.data[CONF_REFRESH_TOKEN] != before
    assert {entry.data[CONF_REFRESH_TOKEN]} == server.refresh
    assert STATE_UNAVAILABLE not in seen


async def test_signed_out_elsewhere(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """Home Assistant asks for the password, and goes on after it."""
    server.password = "a new one"
    await server.end_session()
    await eventually(lambda: hass.config_entries.flow.async_progress())
    (flow,) = hass.config_entries.flow.async_progress()
    assert flow["context"]["source"] == SOURCE_REAUTH
    assert state(hass, ONE) == STATE_UNAVAILABLE

    result = await hass.config_entries.flow.async_configure(flow["flow_id"], {"password": PASSWORD})
    assert result["errors"] == {"base": "invalid_auth"}
    result = await hass.config_entries.flow.async_configure(flow["flow_id"], {"password": "a new one"})
    assert result["reason"] == "reauth_successful"
    await eventually(lambda: state(hass, ONE) == "open" and server.live)


async def test_other_account_at_reauth(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """The entry never changes to somebody else's account."""
    await server.end_session()
    await eventually(lambda: hass.config_entries.flow.async_progress())
    (flow,) = hass.config_entries.flow.async_progress()
    server.account_id = "account-2"
    result = await hass.config_entries.flow.async_configure(flow["flow_id"], {"password": PASSWORD})
    assert result["reason"] == "wrong_account"
    assert server.logouts == 1


async def test_start_without_server(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """Home Assistant tries again later by itself."""
    server.down = True
    await hass.config_entries.async_reload(entry.entry_id)
    assert entry.state is ConfigEntryState.SETUP_RETRY


async def test_unload_and_remove(hass: HomeAssistant, server: FakeServer, entry: ConfigEntry) -> None:
    """Unloading ends the connection, removing also the sign-in."""
    await hass.config_entries.async_unload(entry.entry_id)
    await eventually(lambda: not server.live)
    assert server.logouts == 0
    await hass.config_entries.async_remove(entry.entry_id)
    assert server.logouts == 1

"""The user's account on the Smart Home server: sign-in, devices, commands, live updates.

Nothing in here depends on Home Assistant. No password, token or answer of the
server is ever written to the log or put into the text of an error.
"""

import asyncio
from collections.abc import Awaitable, Callable
from dataclasses import dataclass
import json
import time
from typing import Any

from aiohttp import ClientError, ClientSession, ClientTimeout, ClientWSTimeout, WSMsgType
from yarl import URL

CLIENT_NAME = "Home Assistant"  # how the server lists this sign-in
TIMEOUT_S = 15
RENEW_BEFORE_S = 30
SILENCE_S = 75  # the server says something at least every 30 s
TOKEN_ENDED = 4401  # the close code of the live connection
MAX_CHANNEL = 32  # the highest number a shutter or a light can have


class SmartHomeError(Exception):
    """Something went wrong."""


class InvalidServerError(SmartHomeError):
    """This is not a usable server address."""


class SmartHomeConnectionError(SmartHomeError):
    """The server cannot be reached, or does not answer like one."""


class SmartHomeAuthError(SmartHomeError):
    """Wrong e-mail or password, or this sign-in has ended."""


class SmartHomeApiError(SmartHomeError):
    """The server refused a request."""

    def __init__(self, code: str) -> None:
        """Keep the server's reason."""
        super().__init__(code)
        self.code = code


@dataclass(frozen=True, slots=True)
class Shutter:
    """One shutter of a controller."""

    channel: int
    name: str
    position: int | None  # 0 closed, 100 open, None unknown
    motion: str  # opening, closing or idle


@dataclass(frozen=True, slots=True)
class Light:
    """One light of a controller. It shares the numbers with the shutters."""

    channel: int
    name: str
    on: bool | None  # None unknown


type Channel = Shutter | Light


@dataclass(frozen=True, slots=True)
class Device:
    """One controller. No channels: it has none, or has not reported anything yet."""

    id: str
    name: str
    firmware: str
    online: bool
    channels: dict[int, Channel]  # by number, in the order of the controller


def server_address(text: str) -> str:
    """Return the address of a server. Only https: the password is sent there."""
    try:
        url = URL(text.strip())
        valid = url.scheme == "https" and url.host and url.port
    except ValueError as err:
        raise InvalidServerError("not an address") from err
    if not valid or url.user or url.password or url.query_string or url.fragment:
        raise InvalidServerError("not a plain https address")
    return str(url).rstrip("/")


def parse_channels(state: Any) -> dict[int, Channel] | None:
    """Read the shutters and lights from a device's state. Everything is checked.

    They stay in the order in which the controller reports them. None: nothing was
    reported. That is not the same as a controller that reports no channel.
    """
    reported = state.get("channels") if isinstance(state, dict) else None
    if not isinstance(reported, list):
        return None
    channels: dict[int, Channel] = {}
    for c in reported:
        if not isinstance(c, dict):
            continue
        number = c.get("ch")
        if type(number) is not int or not 1 <= number <= MAX_CHANNEL:
            continue
        match c.get("cap", "cover"):  # old firmware has only shutters and does not say so
            case "cover":
                channels[number] = _parse_shutter(number, c)
            case "onoff":
                channels[number] = _parse_light(number, c)
    return channels


def _parse_shutter(number: int, c: dict[str, Any]) -> Shutter:
    position = c.get("position")
    known = c.get("positionKnown") is not False and type(position) in (int, float)
    return Shutter(
        channel=number,
        name=str(c.get("name") or f"Shutter {number}")[:64],
        position=round(min(100, max(0, position))) if known else None,
        motion=str(c.get("motion")),
    )


def _parse_light(number: int, c: dict[str, Any]) -> Light:
    on = c.get("on")
    return Light(
        channel=number,
        name=str(c.get("name") or f"Light {number}")[:64],
        on=on if isinstance(on, bool) else None,
    )


def parse_device(d: Any) -> Device | None:
    """Read one device of the list."""
    if not isinstance(d, dict) or not isinstance(d.get("id"), str) or not d["id"]:
        return None
    return Device(
        id=d["id"],
        name=str(d.get("name") or d["id"])[:64],
        firmware=str(d.get("firmware") or "")[:32],
        online=d.get("online") is True,
        channels=parse_channels(d.get("state")) or {},
    )


class SmartHomeClient:
    """A signed-in user.

    `on_refresh_token` must store the token it is given: each one works only once.
    """

    def __init__(
        self,
        session: ClientSession,
        server: str,
        refresh_token: str | None = None,
        on_refresh_token: Callable[[str], None] | None = None,
    ) -> None:
        """Prepare; nothing is sent yet."""
        self._session = session
        self._server = server
        self.refresh_token = refresh_token
        self._on_refresh_token = on_refresh_token
        self._access_token: str | None = None
        self._renew_at = 0.0
        self._renewal: asyncio.Task[None] | None = None

    # ---- sign-in

    async def async_login(self, email: str, password: str) -> None:
        """Sign in. The password is not kept."""
        body = {"email": email, "password": password, "clientName": CLIENT_NAME}
        try:
            self._keep(await self._send("POST", "/v1/auth/login", body))
        except SmartHomeApiError as err:
            if err.code != "bad_request":
                raise
            raise SmartHomeAuthError("not an e-mail address") from err

    async def async_logout(self) -> None:
        """End this sign-in on the server."""
        await self._request("POST", "/v1/auth/logout")

    async def _async_access_token(self) -> str:
        if self._access_token is None or time.monotonic() >= self._renew_at:
            # One renewal at a time, whoever asks. It also finishes when the one who
            # asked is cancelled: otherwise the new refresh token would be lost.
            if self._renewal is None:
                self._renewal = asyncio.create_task(self._async_renew())
            await asyncio.shield(self._renewal)
        assert self._access_token is not None
        return self._access_token

    async def _async_renew(self) -> None:
        try:
            if self.refresh_token is None:
                raise SmartHomeAuthError("not signed in")
            self._keep(await self._send("POST", "/v1/auth/refresh", {"refreshToken": self.refresh_token}))
        finally:
            self._renewal = None

    def _keep(self, answer: Any) -> None:
        answer = answer if isinstance(answer, dict) else {}
        access, refresh, expires = (answer.get(k) for k in ("accessToken", "refreshToken", "expiresInS"))
        if not isinstance(access, str) or not isinstance(refresh, str) or not isinstance(expires, int):
            raise SmartHomeConnectionError("unexpected answer")
        self._access_token = access
        self._renew_at = time.monotonic() + expires - RENEW_BEFORE_S
        self.refresh_token = refresh
        if self._on_refresh_token:
            self._on_refresh_token(refresh)

    def _reject(self, token: str) -> None:
        if self._access_token == token:
            self._access_token = None

    # ---- account and devices

    async def async_account(self) -> tuple[str, str]:
        """Return the ID and the e-mail address of the account."""
        me = await self._request("GET", "/v1/me")
        if not isinstance(me, dict) or not isinstance(me.get("id"), str) or not isinstance(me.get("email"), str):
            raise SmartHomeConnectionError("unexpected answer")
        return me["id"], me["email"]

    async def async_devices(self) -> dict[str, Device]:
        """Return all controllers of the account, by ID."""
        answer = await self._request("GET", "/v1/devices")
        devices = answer.get("devices") if isinstance(answer, dict) else None
        if not isinstance(devices, list):
            raise SmartHomeConnectionError("unexpected answer")
        return {d.id: d for d in map(parse_device, devices) if d}

    async def async_command(self, device_id: str, channel: int, action: str, position: int | None = None) -> None:
        """Move or stop one shutter, or switch one light.

        Not sent again after a lost connection: nothing must move or go on later,
        when nobody expects it.
        """
        body: dict[str, Any] = {"channel": channel, "action": action}
        if position is not None:
            body["position"] = position
        await self._request("POST", f"/v1/devices/{device_id}/commands", body)

    # ---- live updates

    async def async_listen(self, on_message: Callable[[dict[str, Any]], Awaitable[None]]) -> None:
        """Hand on what the server reports, until the access token ends (15 minutes).

        Raises when the connection is lost or refused.
        """
        token = await self._async_access_token()
        ready = False
        try:
            async with asyncio.timeout(TIMEOUT_S):
                ws = await self._session.ws_connect(
                    "ws" + self._server.removeprefix("http") + "/v1/live",
                    timeout=ClientWSTimeout(ws_receive=SILENCE_S, ws_close=5),
                )
            async with ws:
                await ws.send_json({"type": "auth", "token": token})
                async for message in ws:
                    if message.type is not WSMsgType.TEXT:
                        continue
                    content = json.loads(message.data)
                    if not isinstance(content, dict):
                        continue
                    ready = ready or content.get("type") == "ready"
                    await on_message(content)
        except (ClientError, TimeoutError, ValueError) as err:
            raise SmartHomeConnectionError(type(err).__name__) from err
        if ws.close_code == TOKEN_ENDED:
            self._reject(token)
            if ready:
                return
        raise SmartHomeConnectionError("the live connection ended")

    # ---- requests

    async def _request(self, method: str, path: str, body: dict[str, Any] | None = None) -> Any:
        token = await self._async_access_token()
        try:
            return await self._send(method, path, body, token)
        except SmartHomeAuthError:
            # Refused before anything happened, so a command may be sent once more.
            self._reject(token)
            return await self._send(method, path, body, await self._async_access_token())

    async def _send(self, method: str, path: str, body: dict[str, Any] | None = None, token: str | None = None) -> Any:
        try:
            async with self._session.request(
                method,
                self._server + path,
                json=body,
                headers={"Authorization": f"Bearer {token}"} if token else None,
                timeout=ClientTimeout(total=TIMEOUT_S),
                allow_redirects=False,  # a password only goes to the address the user entered
            ) as response:
                status, text = response.status, await response.text()
        except (ClientError, TimeoutError, UnicodeError) as err:
            raise SmartHomeConnectionError(type(err).__name__) from err
        try:
            answer = json.loads(text) if text else None
        except ValueError:
            answer = None
            if status < 300:
                raise SmartHomeConnectionError("unexpected answer") from None
        if status < 300:
            return answer
        if status == 401:
            raise SmartHomeAuthError("the sign-in was refused or has ended")
        code = answer.get("error") if isinstance(answer, dict) else None
        if status < 400 or status >= 500 or not isinstance(code, str):
            raise SmartHomeConnectionError(f"HTTP {status}")
        raise SmartHomeApiError(code)

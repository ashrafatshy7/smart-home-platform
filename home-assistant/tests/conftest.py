"""A small stand-in for the Smart Home server, with the same interface and rules."""

import asyncio
from collections.abc import AsyncGenerator, Callable
from itertools import count
from typing import Any

from aiohttp import WSCloseCode, web
from aiohttp.test_utils import TestServer
import pytest

EMAIL = "user@example.com"
PASSWORD = "not a real password"
DEVICE = "C6-0000000A"


def channel(ch: int, position: int = 100, **more: Any) -> dict[str, Any]:
    """One shutter as the controller reports it."""
    return {
        "ch": ch,
        "name": f"Shutter {ch}",
        "cap": "cover",
        "state": "open",
        "position": position,
        "estimated": True,
        "positionKnown": True,
        "motion": "idle",
        **more,
    }


def light(ch: int, on: bool = False, **more: Any) -> dict[str, Any]:
    """One light as the controller reports it."""
    return {"ch": ch, "name": f"Light {ch}", "cap": "onoff", "on": on, **more}


def device(device_id: str = DEVICE, **more: Any) -> dict[str, Any]:
    """One controller as the server lists it."""
    return {
        "id": device_id,
        "name": "Living room",
        "icon": "blinds",
        "favorite": True,
        "roomId": None,
        "type": "dual_shutter",
        "channels": 2,
        "firmware": "3.3.0",
        "online": True,
        "state": {"channels": [channel(1), channel(2, 40)]},
        "updatedAt": None,
        **more,
    }


class FakeServer:
    """One account. Refresh tokens work once, like on the real server."""

    def __init__(self) -> None:
        """Start with one controller."""
        self.url = ""
        self.account_id = "account-1"
        self.password = PASSWORD
        self.devices = [device()]
        self.commands: list[tuple[str, dict[str, Any]]] = []
        self.command_error: tuple[int, str] | None = None
        self.down = False
        self.logins = 0
        self.logouts = 0
        self.access: set[str] = set()
        self.refresh: set[str] = set()
        self.issued: list[str] = []
        self.live: set[web.WebSocketResponse] = set()
        self._number = count(1)

    def _tokens(self) -> web.Response:
        n = next(self._number)
        access, refresh = f"access-secret-{n}", f"refresh-secret-{n}"
        self.access.add(access)
        self.refresh.add(refresh)
        self.issued += [access, refresh]
        return web.json_response({"accessToken": access, "expiresInS": 900, "refreshToken": refresh})

    @staticmethod
    def _error(status: int, code: str) -> web.Response:
        return web.json_response({"error": code}, status=status)

    async def handle(self, request: web.Request) -> web.StreamResponse:
        """Answer every request."""
        if self.down:
            return web.Response(status=502, text="<html>Bad gateway</html>")
        path = request.path.removeprefix("/v1")
        if path == "/live":
            return await self._live(request)
        body = await request.json() if request.can_read_body else None
        if path == "/auth/login":
            if body["email"] != EMAIL or body["password"] != self.password:
                return self._error(401, "wrong_credentials")
            self.logins += 1
            return self._tokens()
        if path == "/auth/refresh":
            if body["refreshToken"] not in self.refresh:
                return self._error(401, "unauthorized")
            self.refresh.remove(body["refreshToken"])
            return self._tokens()
        if request.headers.get("Authorization", "").removeprefix("Bearer ") not in self.access:
            return self._error(401, "unauthorized")
        if path == "/auth/logout":
            self.logouts += 1
            return web.Response(status=204)
        if path == "/me":
            return web.json_response({"id": self.account_id, "email": EMAIL, "createdAt": "2026-01-01"})
        if path == "/devices":
            return web.json_response({"devices": self.devices})
        if path.endswith("/commands"):
            if self.command_error:
                return self._error(*self.command_error)
            self.commands.append((path.split("/")[2], body))
            return web.Response(status=202)
        return self._error(404, "not_found")

    async def _live(self, request: web.Request) -> web.StreamResponse:
        ws = web.WebSocketResponse()
        await ws.prepare(request)
        hello = await ws.receive_json()
        if hello.get("type") != "auth" or hello.get("token") not in self.access:
            await ws.close(code=4401)
            return ws
        self.live.add(ws)
        await ws.send_json({"type": "ready"})
        async for _ in ws:
            pass
        self.live.discard(ws)
        return ws

    # ---- what happens on the server

    async def send(self, message: dict[str, Any]) -> None:
        """Tell everybody who listens."""
        for ws in list(self.live):
            await ws.send_json(message)

    async def close_live(self, code: int = WSCloseCode.GOING_AWAY) -> None:
        """End the live connections."""
        for ws in list(self.live):
            await ws.close(code=code)

    async def end_session(self) -> None:
        """Sign out from another place, or change the password."""
        self.access.clear()
        self.refresh.clear()
        await self.close_live(4401)


@pytest.fixture(autouse=True)
def _custom_integrations(enable_custom_integrations: None) -> None:
    """Let Home Assistant load the integration from this folder."""


@pytest.fixture(autouse=True)
def _short_waits(monkeypatch: pytest.MonkeyPatch) -> None:
    """Do not wait seconds before a new connection."""
    monkeypatch.setattr("custom_components.smarthome.coordinator.MAX_WAIT_S", 0.01)


@pytest.fixture
async def server(socket_enabled: None) -> AsyncGenerator[FakeServer]:
    """Run the stand-in on this computer."""
    fake = FakeServer()
    app = web.Application()
    app.router.add_route("*", "/{path:.*}", fake.handle)
    running = TestServer(app, host="127.0.0.1")
    await running.start_server()
    fake.url = str(running.make_url("")).rstrip("/")
    yield fake
    await fake.close_live()
    await running.close()


async def eventually(what: Callable[[], Any], seconds: float = 3) -> None:
    """Wait for something that arrives over the connection."""
    async with asyncio.timeout(seconds):
        while not what():
            await asyncio.sleep(0.01)

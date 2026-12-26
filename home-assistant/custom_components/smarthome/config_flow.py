"""Signing in: the e-mail and password of the app, and the address of the server.

The password is used once, to sign in, and is not stored.
"""

from collections.abc import Mapping
import contextlib
from typing import Any, override

from homeassistant.config_entries import ConfigFlow, ConfigFlowResult
from homeassistant.const import CONF_EMAIL, CONF_PASSWORD, CONF_URL
from homeassistant.data_entry_flow import AbortFlow
from homeassistant.helpers.aiohttp_client import async_get_clientsession
from homeassistant.helpers.selector import TextSelector, TextSelectorConfig, TextSelectorType
import probatio

from .api import (
    InvalidServerError,
    SmartHomeApiError,
    SmartHomeAuthError,
    SmartHomeClient,
    SmartHomeError,
    server_address,
)
from .const import CONF_REFRESH_TOKEN, DEFAULT_SERVER, DOMAIN

EMAIL = TextSelector(TextSelectorConfig(type=TextSelectorType.EMAIL, autocomplete="username"))
PASSWORD = TextSelector(TextSelectorConfig(type=TextSelectorType.PASSWORD, autocomplete="current-password"))
ADDRESS = TextSelector(TextSelectorConfig(type=TextSelectorType.URL))

USER_SCHEMA = probatio.Schema(
    {
        probatio.Required(CONF_EMAIL): EMAIL,
        probatio.Required(CONF_PASSWORD): PASSWORD,
        probatio.Required(CONF_URL): ADDRESS,
    }
)
REAUTH_SCHEMA = probatio.Schema({probatio.Required(CONF_PASSWORD): PASSWORD})


class SmartHomeConfigFlow(ConfigFlow, domain=DOMAIN):
    """One entry for each account."""

    VERSION = 1

    @override
    async def async_step_user(self, user_input: dict[str, Any] | None = None) -> ConfigFlowResult:
        """Sign in for the first time."""
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                server = server_address(user_input[CONF_URL])
            except InvalidServerError:
                errors[CONF_URL] = "invalid_url"
            else:
                data = await self._async_sign_in(server, user_input[CONF_EMAIL], user_input[CONF_PASSWORD], errors)
                if data:
                    return self.async_create_entry(title=data[CONF_EMAIL], data=data)
        # What was typed comes back, except the password.
        shown = {CONF_URL: DEFAULT_SERVER, **(user_input or {})}
        shown.pop(CONF_PASSWORD, None)
        return self.async_show_form(
            step_id="user", data_schema=self.add_suggested_values_to_schema(USER_SCHEMA, shown), errors=errors
        )

    async def async_step_reauth(self, entry_data: Mapping[str, Any]) -> ConfigFlowResult:
        """The sign-in ended, for example because the password was changed."""
        return await self.async_step_reauth_confirm()

    async def async_step_reauth_confirm(self, user_input: dict[str, Any] | None = None) -> ConfigFlowResult:
        """Ask for the password again."""
        entry = self._get_reauth_entry()
        errors: dict[str, str] = {}
        if user_input is not None:
            data = await self._async_sign_in(
                entry.data[CONF_URL], entry.data[CONF_EMAIL], user_input[CONF_PASSWORD], errors
            )
            if data:
                return self.async_update_reload_and_abort(entry, data=data)
        return self.async_show_form(
            step_id="reauth_confirm",
            data_schema=REAUTH_SCHEMA,
            description_placeholders={"email": entry.data[CONF_EMAIL], "server": entry.data[CONF_URL]},
            errors=errors,
        )

    async def _async_sign_in(
        self, server: str, email: str, password: str, errors: dict[str, str]
    ) -> dict[str, Any] | None:
        """Return the data of the entry, or None with the reason in `errors`."""
        client = SmartHomeClient(async_get_clientsession(self.hass), server)
        try:
            await client.async_login(email, password)
            account_id, email = await client.async_account()
        except SmartHomeAuthError:
            errors["base"] = "invalid_auth"
        except SmartHomeApiError as err:
            errors["base"] = "too_many_requests" if err.code == "too_many_requests" else "cannot_connect"
        except SmartHomeError:
            errors["base"] = "cannot_connect"
        if errors:
            return None
        await self.async_set_unique_id(account_id)
        try:
            self._abort_if_unique_id_mismatch(reason="wrong_account")
            if self.source != "reauth":
                self._abort_if_unique_id_configured()
        except AbortFlow:
            # This sign-in is not used: do not leave it open on the server.
            with contextlib.suppress(SmartHomeError):
                await client.async_logout()
            raise
        return {CONF_URL: server, CONF_EMAIL: email, CONF_REFRESH_TOKEN: client.refresh_token}

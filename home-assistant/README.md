# Smart Home for Home Assistant

Adds the shutters of your Smart Home account to Home Assistant. Open, close, stop, set a position, and see every movement as it happens, also when somebody uses the app, the remote control or the wall buttons.

Needs Home Assistant 2026.11 or newer.

## Install

1. In Home Assistant: **Settings → Marketplace → Add from link**, enter `ashrafatshy7/ha-smarthome`, then open it and select **Install**.
2. **Settings → Devices & services → Add integration → Smart Home**.
3. Enter the e-mail and password of the Smart Home app.

All controllers of the account appear by themselves, and so do those you add or remove in the app later. Adding a controller to the account, names and travel times are done in the app.

## Good to know

- The position is calculated from the travel time. After a power cut it can be unknown until the shutter has run to an end once; Home Assistant then shows *Unknown*, and all buttons work.
- A shutter is *unavailable* while its controller or the server has no connection. A command that could not be delivered is not sent again later.
- To end the access of Home Assistant, delete the integration's entry, or change your password in the app.

## Your data

- The password is used once, to sign in. Home Assistant stores the e-mail, the server address and a token that is replaced all the time and can be cancelled.
- The integration only talks to the Smart Home server, always encrypted, with the rights of your own account.
- This repository contains no passwords, keys or private addresses, and the integration needs none.

## Development

The server address in the sign-in form is the production server. To test with another server, enter its address there; it must start with `https://`. Do not write it into the code.

```bash
pip install pytest-homeassistant-custom-component
pytest
```

The tests run the integration in a real Home Assistant against a stand-in for the server. `tests/test_public.py` fails when a secret or an unknown address gets into this folder.

# Usage

## Basic tests

```
cd esp_amp_basic_tests
idf.py set-target <target>
pytest --target <target>
```

## Light sleep tests

These tests require an LP subcore.

```
cd esp_amp_light_sleep_tests
idf.py set-target <target>
pytest --target <target>
```

## Subcore reload tests

[Build and run the subcore reload tests](esp_amp_reload_tests/README.md).

## Upgrading test dependencies

> Make sure you have **[uv](https://github.com/astral-sh/uv)** installed.

```
uv lock --upgrade
```

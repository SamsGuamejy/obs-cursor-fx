/*
Plugin Name
Copyright (C) <Year> <Developer> <Email Address>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

/*
 * Non-Windows stub.
 *
 * cursor-fx is a Windows-only plugin (it relies on Win32 cursor APIs). On
 * macOS/Linux this stub is compiled instead of the real implementation
 * (src/cursor-fx.c) so the cross-platform build/CI still produces a valid,
 * no-op module. The actual plugin is in src/cursor-fx.c, compiled on Windows.
 */

#include <obs-module.h>
#include <plugin-support.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

bool obs_module_load(void)
{
	obs_log(LOG_INFO, "cursor-fx %s loaded (no-op: this plugin only works on Windows)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void) {}

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "jni/applets/web_browser.h"

#include "frontend_client.h"

#include "common/logging.h"

namespace Common::Android::WebBrowser {

void AndroidWebBrowser::OpenLocalWebPage(const std::string& local_url, ExtractROMFSCallback extract_romfs_callback, OpenWebPageCallback callback) const {
    LOG_WARNING(Frontend, "(STUBBED)");
    callback(Service::AM::Frontend::WebExitReason::WindowClosed, "");
}

void AndroidWebBrowser::OpenExternalWebPage(const std::string& external_url, OpenWebPageCallback callback) const {
    FrontendClient::Instance().NativeLibrary_openExternalUrl(external_url);
    callback(Service::AM::Frontend::WebExitReason::WindowClosed, external_url);
}

} // namespace Common::Android::WebBrowser

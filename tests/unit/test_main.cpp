#include "../test_framework.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <crtdbg.h>
static inline int setenv(const char* name, const char* value, int) { return _putenv_s(name, value); }
#endif

#ifndef PHANTOMX_TEST_POI_DEV_CONF
#define PHANTOMX_TEST_POI_DEV_CONF ""
#endif

int main() {
  // Unit tests exercise wallet RPCs for several networks. Keep every keystore
  // in a disposable temp datadir so a test run never writes to the operator's
  // ~/.phantomx/{testnet,regtest} directories.
  {
    const auto test_datadir = std::filesystem::temp_directory_path() / "phantomx_unit_test_datadir";
    std::error_code ec;
    std::filesystem::remove_all(test_datadir, ec);
    std::filesystem::create_directories(test_datadir, ec);
    if (!ec) setenv("PHANTOMX_DATADIR", test_datadir.string().c_str(), 1);
  }

  if (PHANTOMX_TEST_POI_DEV_CONF[0] != '\0') {
    setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_DEV_CONF, 1);
  }
#ifdef _DEBUG
  // A Debug CRT assertion normally opens a modal dialog. On a headless CI
  // runner that dialog never gets dismissed, so the test binary appears to
  // hang indefinitely. Send assertions/errors to stderr instead so CTest can
  // report the failure.
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
  return phantomx::test::run_all();
}

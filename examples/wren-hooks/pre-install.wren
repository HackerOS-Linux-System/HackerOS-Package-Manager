import "hpm" for Hpm

// pre-install / pre-remove block the operation when they fail.
if (Hpm.arch != "x86_64") {
  Hpm.fail("this package only supports x86_64, found %(Hpm.arch)")
}

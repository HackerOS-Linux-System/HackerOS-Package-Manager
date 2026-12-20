import "hpm" for Hpm
import "helpers" for Helpers   // hooks/helpers.wren (optional helper module)

Hpm.log("installed %(Hpm.pkgName) %(Hpm.pkgVersion) (%(Hpm.arch))")

// Write a marker next to the package files
var marker = Hpm.join(Hpm.storePath, ".installed-by-hook")
Hpm.write(marker, Helpers.stamp(Hpm.pkgVersion))

// Run a program: argv list, never a shell
if (Hpm.which("update-desktop-database") != null) {
  Hpm.exec("update-desktop-database", [Hpm.join(Hpm.home, ".local/share/applications")])
}

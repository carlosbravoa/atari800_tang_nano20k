# Where Gowin is installed: the directory that has IDE/ in it
GOWIN_HOME ?= $(HOME)/Documents/gowin
# Gowin's bundled libraries, for gw_sh only: exported globally they break other programs
GOWIN_SH = LD_LIBRARY_PATH="$(GOWIN_HOME)/IDE/lib" QT_PLUGIN_PATH="$(GOWIN_HOME)/IDE/plugins/qt" QT_QPA_PLATFORM=minimal "$(GOWIN_HOME)/IDE/bin/gw_sh"

.PHONY: syn clean

# Full build: synthesis, place & route and bitstream
syn:
	@test -x "$(GOWIN_HOME)/IDE/bin/gw_sh" || { echo "No Gowin in $(GOWIN_HOME): make syn GOWIN_HOME=/path/to/gowin"; false; }
	cd $(dir $(abspath $(lastword $(MAKEFILE_LIST)))) && $(GOWIN_SH) build.tcl

clean:
	rm -rf impl/

#!/usr/bin/make -f

BUILD := ./build
PO_DIR := ./po
XDGDIR := ./desktop-in

DESKTOP_IN := $(wildcard $(XDGDIR)/*.desktop.in)
DESKTOP := $(patsubst $(XDGDIR)/%.desktop.in,$(BUILD)/%.desktop,$(DESKTOP_IN))

all: desktop

desktop: $(DESKTOP)
	cp -- $^ ../

# msgfmt requires this file even when LINGUAS is set in the environment.
$(PO_DIR)/LINGUAS:
	@test -n "$(wildcard $(PO_DIR)/*.po)" || { echo "No desktop translation catalogs found" >&2; exit 1; }
	printf '%s\n' $(sort $(basename $(notdir $(wildcard $(PO_DIR)/*.po)))) > $@

# Rebuild with the current catalog contents, language list and overrides.
$(BUILD)/%.desktop: $(XDGDIR)/%.desktop.in $(PO_DIR)/LINGUAS FORCE
	@mkdir -p $(BUILD)
	msgfmt --desktop --template $< -d $(PO_DIR) -o $@.tmp
	sed -e '/^#/d' -e 's/^\([[:alnum:]-]*\)\[mx-samba-config-desktop_/\1[/' $@.tmp > $@
	@rm -f -- $@.tmp

locale: $(LOCALE)

$(BUILD)/locale/%/$(LCMSGS): $(PO_DIR)/%.po
	@mkdir -p $(BUILD)/locale/$*/LC_MESSAGES
	msgfmt $< -o $@

clean:
	rm -rf -- $(BUILD)

.DELETE_ON_ERROR:
.PHONY: all clean desktop locale FORCE

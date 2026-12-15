# Dependencies: CONTRIBUTING.md, "Install Dependencies".

.PHONY: all build build-auth build-app test-auth \
        package package-app \
        verify-setup verify-images verify-pkg verify-build vm-verify \
        clean clean-auth clean-app help

BUILD_TYPE   ?= Release
AUTH_BUILD   := auth/build
# Extra CMake flags, e.g. CMAKE_ARGS=-DBUILD_TESTS=ON
CMAKE_ARGS   ?=
APP_DIR      := app
VERSION      ?= $(shell git describe --tags --always 2>/dev/null || echo "0.1.0")

all: build

build: build-auth build-app

package: package-app

build-auth:
	@echo "==> [auth] Configuring CMake (BUILD_TYPE=$(BUILD_TYPE))…"
	cmake -S auth -B $(AUTH_BUILD) \
	      -Werror=deprecated \
	      -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
	      -DPROJECT_VERSION=$(VERSION) \
	      $(CMAKE_ARGS)
	@echo "==> [auth] Building…"
	cmake --build $(AUTH_BUILD) --config $(BUILD_TYPE) --parallel

test-auth:
	$(MAKE) build-auth CMAKE_ARGS="$(CMAKE_ARGS) -DBUILD_TESTS=ON"
	ctest --test-dir $(AUTH_BUILD) --output-on-failure

clean-auth:
	@echo "==> [auth] Cleaning build directory…"
	rm -rf $(AUTH_BUILD)

# Cargo.toml carries the app version (CARGO_PKG_VERSION, bundle names), so
# VERSION is stamped in for the build and Cargo.toml/Cargo.lock are put back
# after, even on failure, so a build never leaves tracked files modified.
# RPM versions may not contain "-", so a prerelease (1.5.0-rc1) gets its RPM
# repackaged as Version 1.5.0, Release 0.rc1: sorts before the final 1.5.0-1.
build-app: build-auth
	@echo "==> [app] Installing JS dependencies…"
	cd $(APP_DIR) && bun install --frozen-lockfile
	@echo "==> [app] Building Tauri application (version $(VERSION))…"
	@set -e; \
	  src="$(CURDIR)/$(APP_DIR)/src-tauri"; bak="$$src/target/version-stamp"; \
	  mkdir -p "$$bak"; cp "$$src/Cargo.toml" "$$src/Cargo.lock" "$$bak/"; \
	  trap 'cp "$$bak/Cargo.toml" "$$bak/Cargo.lock" "$$src/"' EXIT; \
	  trap 'exit 130' INT TERM; \
	  sed -i -E 's/^version = "[^"]*"/version = "$(VERSION)"/' "$$src/Cargo.toml"; \
	  cd $(APP_DIR); \
	  case "$(VERSION)" in \
	    *-*) \
	      rpm_ver="$$(echo '$(VERSION)' | cut -d- -f1)"; \
	      rpm_rel="0.$$(echo '$(VERSION)' | cut -d- -f2- | tr -- - .)"; \
	      bun run tauri build --bundles deb; \
	      bun run tauri bundle --bundles rpm --config \
	        "{\"version\":\"$$rpm_ver\",\"bundle\":{\"linux\":{\"rpm\":{\"release\":\"$$rpm_rel\"}}}}" ;; \
	  *) if [ -n "$$TAURI_BUNDLE_CONFIG" ]; then \
	       bun run tauri build --config "$$TAURI_BUNDLE_CONFIG"; \
	     else \
	       bun run tauri build; \
	     fi ;; \
	  esac

package-app: build-app
	@echo "==> [app] Tauri packages are in app/src-tauri/target/release/bundle/"
	@ls app/src-tauri/target/release/bundle/deb/*.deb \
	     app/src-tauri/target/release/bundle/rpm/*.rpm 2>/dev/null || true

clean-app:
	@echo "==> [app] Cleaning build artifacts…"
	cd $(APP_DIR) && cargo clean --manifest-path src-tauri/Cargo.toml 2>/dev/null || true
	rm -rf $(APP_DIR)/dist

clean: clean-auth clean-app

# Container checks of the built packages: test/README.md.
DISTRO ?= all
CHECKS ?= install,pam,tpm,uninstall
JOBS   ?= 8

verify-setup:
	@test/setup.sh

verify-images:
	@test/setup.sh --images

verify-pkg:
	@SLOW="$(SLOW)" test/container/run.sh $(DISTRO) $(CHECKS)

# all = debian-13, fedora-45, arch. JOBS caps the compile jobs (default 8).
verify-build:
	@JOBS=$(JOBS) test/container/build.sh $(DISTRO)

# KVM checks. Only DISTRO=nixos (a NixOS test, test/nix/) so far; the other
# distros go to test/kvm/vm.sh once it exists: replace the `*)` branch.
vm-verify:
	@case "$(DISTRO)" in \
	  nixos) test/nix/build.sh pam-test ;; \
	  *) echo "vm-verify: DISTRO=$(DISTRO) is not implemented yet (only nixos)" >&2; exit 2 ;; \
	esac

help:
	@echo ""
	@echo "  Usage: make [target] [VAR=value …]"
	@echo ""
	@echo "  Targets:"
	@echo "    build          Build both auth and app (default)"
	@echo "    build-auth     Configure + build the C++ PAM module only"
	@echo "    test-auth      Build auth with tests and run them (ctest)"
	@echo "    build-app      Install JS deps + build the Tauri app only"
	@echo "    package        Build + package everything into combined Linux bundles"
	@echo "    package-app    Show Tauri combined bundle output paths"
	@echo "    verify-setup   First-run setup of the container checks (test/README.md)"
	@echo "    verify-images  (Re)build the container guest images only"
	@echo "    verify-pkg     Install, check and remove the built packages in containers"
	@echo "    verify-build   Build auth and run its unit tests in distro containers"
	@echo "    vm-verify      KVM checks (only DISTRO=nixos so far: NixOS PAM test)"
	@echo "    clean          Remove all build output"
	@echo "    clean-auth     Remove auth/build/"
	@echo "    clean-app      Remove app build artifacts"
	@echo ""
	@echo "  Variables:"
	@echo "    BUILD_TYPE     CMake build type (default: Release)"
	@echo "    VERSION        Package version (default: git tag or 0.1.0)"
	@echo "    CMAKE_ARGS     Extra CMake flags, e.g. -DBIOPASS_TPM12=ON"
	@echo "    DISTRO         verify-pkg/verify-build: a name from test/distros/, nix (verify-pkg), or all (default)"
	@echo "    CHECKS         verify-pkg: comma list (default: install,pam,tpm,uninstall)"
	@echo "    SLOW           verify-pkg: SLOW=1 adds the 60 s hanging-helper check"
	@echo "    PKG, PKG_DIR   verify-pkg: package file or folder to test"
	@echo "    JOBS           verify-build: parallel compile jobs (default: 8)"
	@echo ""

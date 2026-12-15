# NixOS test of the Biopass module: PAM (20-pam P1-P5) and keyring (30-tpm
# T1-T2) checks in a NixOS VM, the Nix counterpart of test/guest/. Built from
# checks.nix (pamTest) by `make vm-verify DISTRO=nixos`. Needs KVM.
#
# Not covered here:
#   - P3 hanging helper (the 60 s helper timeout): SLOW=1 only on the other
#     distros, left out.
#   - P6 chauthtok: the module adds no `password` rule on NixOS (see the
#     comment in nix/module.nix), so the keyring update is tested by running
#     `biopass-keyring update` directly instead.
#   - T3 TPM 1.2: nixpkgs has no tcsd service set up for it; T1 "no TPM" runs
#     on a second VM without a TPM.
# The helper is replaced at /usr/bin/biopass-helper, which on NixOS is a
# tmpfiles symlink outside the read-only store, so no package override is
# needed for the stub checks.
{ pkgs, package, module }:

let
  password = "bp-Correct-42";
in
pkgs.testers.runNixOSTest {
  name = "biopass-pam";

  defaults = {
    imports = [ module ];
    programs.biopass = {
      enable = true;
      inherit package;
    };
    users.users.bpuser = {
      isNormalUser = true;
      extraGroups = [ "wheel" ];
      inherit password;
    };
    environment.systemPackages = [ pkgs.pamtester ];
    # The module alone, nothing else in the stack (test/guest/fixtures/pam.d/biopass-only).
    security.pam.services.biopass-only.text = ''
      auth     required  ${package}/lib/security/libbiopass_pam.so
      account  required  pam_permit.so
    '';
  };

  nodes = {
    machine = {
      virtualisation.tpm.enable = true;
    };
    notpm = { };
  };

  testScript = ''
    import shlex

    PW = "${password}"
    HELPER = "/usr/bin/biopass-helper"
    KEYRING = "/usr/libexec/biopass/biopass-keyring"
    STORE = "/usr/libexec/biopass/biopass-store"

    # Every check runs and is reported; the test fails at the end if any did.
    failures = []


    def check(desc, fn):
        try:
            with subtest(desc):
                fn()
            print(f"ok - {desc}")
        except Exception as e:
            print(f"not ok - {desc}: {e}")
            failures.append(desc)


    def need(cond, msg=""):
        if not cond:
            raise AssertionError(msg)


    def auth(m, service, pw):
        """pamtester exit code: 0 only when PAM authenticated bpuser."""
        return m.execute(
            f"printf '%s\\n' {shlex.quote(pw)} | pamtester {service} bpuser authenticate 2>&1"
        )[0]


    def rc_is(m, want, cmd):
        rc, out = m.execute(cmd + " 2>&1")
        need(rc == want, f"{cmd!r}: exit {rc}, want {want}\n{out}")


    def via_pkexec(cmd):
        """As pkexec runs it: root, with PKEXEC_UID naming bpuser."""
        return f"PKEXEC_UID={UID} {cmd}"


    def password_login(m, what):
        for svc in ["sudo", "login"]:
            check(f"{what}: correct password is accepted ({svc})",
                  lambda: need(auth(m, svc, PW) == 0))
            check(f"{what}: wrong password is rejected ({svc})",
                  lambda: need(auth(m, svc, "not-" + PW) != 0))
            check(f"{what}: empty password is rejected ({svc})",
                  lambda: need(auth(m, svc, "") != 0))


    def module_denies(m, what):
        check(f"{what}: module alone does not authenticate",
              lambda: need(auth(m, "biopass-only", PW) != 0))


    def set_helper(m, body):
        m.succeed(f"rm -f {HELPER}")
        if body is not None:
            m.succeed(
                f"printf '#!/bin/sh\\n%s\\n' {shlex.quote(body)} > {HELPER}; chmod 0755 {HELPER}"
            )


    def restore_helper(m):
        m.succeed(f"rm -f {HELPER}; systemd-tmpfiles --create --prefix={HELPER}")
        m.succeed(f"test -x {HELPER}")


    start_all()
    machine.wait_for_unit("multi-user.target")
    notpm.wait_for_unit("multi-user.target")

    UID = machine.succeed("id -u bpuser").strip()
    need(UID == notpm.succeed("id -u bpuser").strip(), "bpuser uid differs between VMs")
    SEALED = f"/var/lib/biopass/keyring/{UID}.sealed"

    # --- wiring -----------------------------------------------------------
    def links_exist():
        for p in [HELPER, KEYRING, STORE, "/usr/lib/biopass", "/usr/share/biopass"]:
            machine.succeed(f"test -e {p}")


    def helper_loads():
        # Its exit status means nothing outside a PAM request; the loader's does.
        out = machine.execute(f"LD_BIND_NOW=1 {HELPER} --version 2>&1")[1]
        for bad in ["GLIBC", "error while loading", "symbol lookup error", "not found"]:
            need(bad not in out, out)


    def wired(svc):
        lines = [
            ln for ln in machine.succeed(f"cat /etc/pam.d/{svc}").splitlines()
            if ln.startswith("auth ")
        ]
        bp = [i for i, ln in enumerate(lines) if "libbiopass_pam.so" in ln]
        unix = [i for i, ln in enumerate(lines) if "pam_unix.so" in ln]
        need(len(bp) == 1 and unix and bp[0] < min(unix), "\n".join(lines))
        need(lines[bp[0]].split()[1] == "sufficient", lines[bp[0]])
        machine.succeed(f"test -f {lines[bp[0]].split()[2]}")


    check("the /usr links of the module exist", links_exist)
    check("biopass-helper starts and resolves all symbols", helper_loads)
    for svc in ["sudo", "login"]:
        check(f"{svc}: Biopass is a sufficient rule before pam_unix", lambda: wired(svc))

    # --- P1, P5: nothing enrolled ------------------------------------------
    module_denies(machine, "P1 no store")
    password_login(machine, "P5 no store")
    sudo_s = "su - bpuser -c 'printf \"%s\\n\" {} | sudo -S -k true'"
    check("P5 real sudo -S as bpuser: correct password",
          lambda: machine.succeed(sudo_s.format(shlex.quote(PW))))
    check("P5 real sudo -S as bpuser: wrong password",
          lambda: machine.fail(sudo_s.format("wrong")))

    # --- P2: helper missing --------------------------------------------------
    set_helper(machine, None)
    module_denies(machine, "P2 helper missing")
    password_login(machine, "P2 helper missing")

    # --- P3: helper replaced by a stub ---------------------------------------
    # Positive control: a stub that claims a match gets through, also in the
    # real sudo and login stacks, or the "not success" checks prove nothing.
    set_helper(machine, "exit 0")
    check("P3 control: stub exit 0 authenticates (biopass-only)",
          lambda: need(auth(machine, "biopass-only", "anything") == 0))
    for svc in ["sudo", "login"]:
        check(f"P3 control: stub exit 0 authenticates ({svc})",
              lambda: need(auth(machine, svc, "not-" + PW) == 0))
    for body in ["exit 1", "exit 2", "exit 77", "kill -9 $$"]:
        set_helper(machine, body)
        module_denies(machine, f"P3 stub '{body}'")
        password_login(machine, f"P3 stub '{body}'")
    restore_helper(machine)

    # --- P4: a store, but no camera, models or fprintd -----------------------
    config = (
        "schema_version: 2\n"
        "strategy:\n  execution_mode: sequential\n  order: [face, fingerprint]\n"
        "methods:\n  face:\n    enable: true\n  fingerprint:\n    enable: true\n"
    )
    request = f"BIOPASS-STORE 1\nexpect-generation 0\nconfig {len(config)}\n{config}end\n"
    check("P4 biopass-store apply creates the store", lambda: machine.succeed(
        f"printf '%s' {shlex.quote(request)} | {STORE} apply --user bpuser"
        f" && test -f /var/lib/biopass/users/{UID}/config.yaml"))
    module_denies(machine, "P4 store")
    password_login(machine, "P4 store")
    machine.execute(f"chmod g+w /var/lib/biopass/users/{UID}/config.yaml")
    module_denies(machine, "P4 group-writable config")
    password_login(machine, "P4 group-writable config")
    machine.execute(f"{STORE} reset --user bpuser")

    # --- T1: keyring exit codes (auth/keyring/keyring_exit.h) ---------------
    for m in [machine, notpm]:
        check(f"T1 {m.name}: usage -> 2", lambda: (
            rc_is(m, 2, KEYRING), rc_is(m, 2, f"{KEYRING} bogus")))
        check(f"T1 {m.name}: bad caller -> 3", lambda: (
            rc_is(m, 3, f"su bpuser -s /bin/sh -c '{KEYRING} seal' </dev/null"),
            rc_is(m, 3, f"env -u PKEXEC_UID {KEYRING} seal </dev/null"),
            rc_is(m, 3, f"PKEXEC_UID=0 {KEYRING} seal </dev/null")))
        check(f"T1 {m.name}: wrong password -> 4", lambda: rc_is(
            m, 4, f"printf wrong | {via_pkexec(KEYRING)} seal"))
        check(f"T1 {m.name}: empty stdin -> 6", lambda: rc_is(
            m, 6, f"{via_pkexec(KEYRING)} seal </dev/null"))
    check("T1 notpm: no TPM -> 7, nothing saved", lambda: (
        notpm.fail("test -e /dev/tpmrm0"),
        rc_is(notpm, 7, f"printf '%s' {shlex.quote(PW)} | {via_pkexec(KEYRING)} seal"),
        notpm.fail(f"test -e {SEALED}")))

    # --- T2: TPM 2.0 (swtpm) --------------------------------------------------
    seal = f"printf '%s' {shlex.quote(PW)} | {via_pkexec(KEYRING)} seal"


    def sealed_root_0600():
        mode = machine.succeed(f"stat -c '%a %U %G' {SEALED}").strip()
        need(mode == "600 root root", mode)


    def update_reseals():
        new = "bp-Changed-43"
        before = machine.succeed(f"sha256sum {SEALED}")
        machine.succeed(f"echo {shlex.quote('bpuser:' + new)} | chpasswd")
        try:
            rc_is(machine, 4, f"printf '%s' {shlex.quote(PW)} | {KEYRING} update bpuser")
            rc_is(machine, 0, f"printf '%s' {shlex.quote(new)} | {KEYRING} update bpuser")
            need(machine.succeed(f"sha256sum {SEALED}") != before, "sealed file unchanged")
        finally:
            machine.succeed(f"echo {shlex.quote('bpuser:' + PW)} | chpasswd")


    check("T2 TPM 2.0 present", lambda: machine.succeed("test -e /dev/tpmrm0"))
    check("T2 seal -> 0", lambda: rc_is(machine, 0, seal))
    check("T2 sealed file is 0600 root", sealed_root_0600)
    check("T2 seal --pcr7 -> 0", lambda: rc_is(machine, 0, seal + " --pcr7"))
    check("T2 password change: update re-seals with the new password", update_reseals)
    check("T2 forget -> 0, files gone", lambda: (
        rc_is(machine, 0, f"{via_pkexec(KEYRING)} forget"),
        machine.fail(f"test -e {SEALED}"),
        machine.fail(f"test -e /var/lib/biopass/keyring/{UID}.mode")))

    # Nothing above may leave the password broken.
    password_login(machine, "end")

    print(f"{len(failures)} check(s) failed")
    assert not failures, "failed: " + "; ".join(failures)
  '';
}

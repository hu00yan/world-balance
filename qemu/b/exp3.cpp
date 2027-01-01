// qemu/b exp3 series (C++ port): blkreplay record + savevm/loadvm branch replay over QMP.
// Usage: exp3 <variant> where variant is exp3 | exp3b | exp3c | exp3d | exp3e | exp3h
#include "qmpexp.hpp"

using namespace qmpexp;

static const char* SOCK = "/tmp/qmp-detsimb.sock";

struct Variant {
    std::string name;
    std::string serial;
    std::string disk;
    std::string rrfile;
    std::string errlog;
    bool blkreplay = true;
    int savevm_attempts = 1;   // 1 = single attempt
    double pre_save_wait = 0.2;
    double record_extra_wait = 0.0;
    bool record_savevm = false;
    bool stop_before_loadvm = false;
};

static std::vector<std::string> base_args(const Variant& v) {
    std::string qemu = "qemu-system-x86_64";
    if (v.name == "exp3h") {
        const char* env = getenv("QEMU_BIN");
        if (env) qemu = env;
        else {
            const char* home = getenv("HOME");
            qemu = std::string(home ? home : ".") + "/qemu-8.2.2/build/qemu-system-x86_64";
        }
    }
    std::vector<std::string> cmd = {qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1", "-m", "512",
                                    "-display", "none", "-no-reboot", "-nodefaults", "-monitor", "none", "-rtc",
                                    "base=2000-01-01T00:00:00", "-kernel", "vmlinuz-virt", "-initrd",
                                    v.name == "exp3h" ? "initramfs.cpio.gz" : "initramfs.cpio.gz", "-cpu",
                                    "qemu64,-rdrand,-rdseed", "-net", "none", "-append",
                                    "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog detsim_forever"};
    if (v.blkreplay) {
        cmd.insert(cmd.end(), {"-drive", "file=" + v.disk + ",if=none,id=img-direct", "-drive",
                               "driver=blkreplay,if=none,image=img-direct,id=img-blkreplay", "-device",
                               "ide-hd,drive=img-blkreplay"});
    } else {
        cmd.insert(cmd.end(), {"-drive", "file=" + v.disk + ",if=none,id=rr"});
    }
    return cmd;
}

static void clean(const Variant& v, bool keep_rr) {
    unlink(SOCK);
    unlink(v.serial.c_str());
    if (!keep_rr) unlink(v.rrfile.c_str());
}

static void run_variant(const Variant& v) {
    clean(v, false);
    std::string create = "qemu-img create -f qcow2 " + v.disk + " 64M";
    if (std::system(create.c_str()) != 0) { std::printf("qemu-img create failed\n"); return; }

    Proc rec;
    auto rec_cmd = base_args(v);
    rec_cmd.insert(rec_cmd.end(), {"-qmp", std::string("unix:") + SOCK + ",server=on,wait=off", "-icount",
                                   "shift=10,sleep=off,align=off,rr=record,rrfile=" + v.rrfile + ",rrsnapshot=init",
                                   "-serial", "file:" + v.serial});
    rec.run(rec_cmd, v.errlog);
    QMP q;
    if (!q.connect_unix(SOCK)) { std::printf("cannot connect qmp %s\n", SOCK); return; }
    if (v.record_savevm) {
        wait_sub(v.serial, "PROBE_START");
        sleep_s(v.pre_save_wait);
        std::string r = q.hmc("savevm s1");
        std::printf("RECORD savevm s1: %s\n", r.c_str());
        std::fflush(stdout);
    }
    std::string h_rec = wait_h(v.serial, 1);
    std::printf("RECORD %s\n", h_rec.c_str());
    std::fflush(stdout);
    if (v.record_extra_wait > 0) sleep_s(v.record_extra_wait);
    rec.terminate();
    rec.wait(15);
    {
        std::string err;
        wbu::read_file(v.errlog, err);
        std::string tail = err.size() > 500 ? err.substr(err.size() - 500) : err;
        std::printf("record stderr: %s\n", tail.c_str());
        std::fflush(stdout);
    }

    clean(v, true);
    Proc rep;
    auto rep_cmd = base_args(v);
    rep_cmd.insert(rep_cmd.end(), {"-S", "-qmp", std::string("unix:") + SOCK + ",server=on,wait=off", "-icount",
                                   "shift=10,sleep=off,align=off,rr=replay,rrfile=" + v.rrfile + ",rrsnapshot=init",
                                   "-serial", "file:" + v.serial});
    rep.run(rep_cmd, v.errlog);
    QMP q2;
    if (!q2.connect_unix(SOCK)) { std::printf("cannot connect qmp %s\n", SOCK); return; }
    q2.cmd("cont");
    wait_sub(v.serial, "PROBE_START");
    sleep_s(v.pre_save_wait);
    q2.cmd("stop");
    bool saved = false;
    std::string last;
    int attempts = v.savevm_attempts < 1 ? 1 : v.savevm_attempts;
    for (int i = 0; i < attempts; i++) {
        last = q2.hmc("savevm s1");
        if (last.find("Error") == std::string::npos) {
            if (attempts > 1) std::printf("SAVEVM OK attempt %d: %s\n", i, last.c_str());
            else std::printf("SAVEVM: %s\n", last.c_str());
            saved = true;
            break;
        }
        q2.cmd("cont");
        sleep_s(0.05);
        q2.cmd("stop");
    }
    if (!saved) std::printf("SAVEVM FAILED after retries: %s\n", last.c_str());
    std::fflush(stdout);
    q2.cmd("cont");
    std::string h0 = wait_h(v.serial, 1);
    std::printf("BRANCH0 %s\n", h0.c_str());
    if (v.stop_before_loadvm) q2.cmd("stop");
    std::printf("LOADVM: %s\n", q2.hmc("loadvm s1").c_str());
    q2.cmd("cont");
    std::string h1 = wait_h(v.serial, 2);
    std::printf("BRANCH1 %s\n", h1.c_str());
    if (v.stop_before_loadvm) q2.cmd("stop");
    std::printf("LOADVM: %s\n", q2.hmc("loadvm s1").c_str());
    q2.cmd("cont");
    std::string h2 = wait_h(v.serial, 3);
    std::printf("BRANCH2 %s\n", h2.c_str());
    std::printf("VERDICT record==b0==b1==b2: %s\n",
                (h_rec == h0 && h0 == h1 && h1 == h2) ? "True" : "False");
    std::fflush(stdout);
    q2.cmd("quit");
    rep.wait(10);
}

int main(int argc, char** argv) {
    std::string variant = argc > 1 ? argv[1] : "exp3";
    const char* home = getenv("HOME");
    if (home) { if (chdir((std::string(home) + "/detsim-b").c_str()) != 0) {} }
    Variant v;
    v.name = variant;
    v.serial = "exp3_serial.log";
    v.disk = "disk3.qcow2";
    v.rrfile = "r3.log";
    v.errlog = "exp3_stderr.log";
    if (variant == "exp3" || variant == "exp3b" || variant == "exp3h") {
        v.serial = "exp3_serial.log";
    } else {
        v.serial = "exp3c_serial.log";
        v.disk = "disk3c.qcow2";
        v.rrfile = "r3c.log";
        v.errlog = "exp3c_stderr.log";
    }
    if (variant == "exp3b" || variant == "exp3h") { v.savevm_attempts = 60; v.record_extra_wait = 2.0; }
    if (variant == "exp3c") { v.record_savevm = true; v.pre_save_wait = 0.4; v.record_extra_wait = 1.0; }
    if (variant == "exp3d") { v.record_savevm = true; v.pre_save_wait = 0.0; v.record_extra_wait = 1.0; }
    if (variant == "exp3e") { v.record_savevm = true; v.pre_save_wait = 0.3; v.record_extra_wait = 1.0; v.savevm_attempts = 20; }
    if (variant == "exp3h") { v.blkreplay = false; v.stop_before_loadvm = true; }
    run_variant(v);
    return 0;
}

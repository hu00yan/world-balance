// detsim x86 6.18: restore an infinite scx slice when a task is picked.
// 6.18 keeps a running task SCX_TASK_QUEUED, so put_prev_task_scx() re-enqueues
// on sched_yield; detsched zeroes p->scx.slice on enq_flags==0 for balance_one()
// to switch, and set_next_task_scx() must restore SCX_SLICE_INF for the picked
// task or it carries slice 0 and is tick-preempted.
#include <fstream>
#include <iostream>
#include <string>

static std::string read_all(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void write_all(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

int main(int argc, char** argv) {
    std::string root = argc > 1 ? argv[1] : "./linux-6.18.71/";
    if (root.empty() || root.back() != '/') root += "/";
    std::string path = root + "kernel/sched/ext.c";
    std::string s = read_all(path);
    if (s.find("detsim: tasks dispatched from our DSQ") != std::string::npos) {
        std::cout << "already patched: kernel/sched/ext.c\n";
        return 0;
    }
    std::string old_s = "\tp->se.exec_start = rq_clock_task(rq);\n\n\t/* see dequeue_task_scx() on why we skip when !QUEUED */\n\tif (SCX_HAS_OP(sch, running)";
    std::string new_s = "\tp->se.exec_start = rq_clock_task(rq);\n\n\t/* detsim: tasks dispatched from our DSQ always run with an infinite slice */\n\tp->scx.slice = SCX_SLICE_INF;\n\n\t/* see dequeue_task_scx() on why we skip when !QUEUED */\n\tif (SCX_HAS_OP(sch, running)";
    size_t pos = s.find(old_s);
    if (pos == std::string::npos) { std::cerr << "PATTERN NOT FOUND in kernel/sched/ext.c\n"; return 1; }
    s.replace(pos, old_s.size(), new_s);
    write_all(path, s);
    std::cout << "patched: kernel/sched/ext.c\n";
    return 0;
}

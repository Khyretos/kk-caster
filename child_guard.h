// child_guard.h: tie a child process's life to ours.
// PR_SET_PDEATHSIG makes the kernel send SIGTERM to the child when its parent dies, even on SIGKILL or a crash,
// so a force-closed Qt-Caster no longer leaves stream workers and gst-launch (with their PipeWire streams) behind.
#pragma once
#include <QProcess>
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>

inline void tieToParent(QProcess *p) {
  const pid_t parent = getpid();
  p->setChildProcessModifier([parent]() {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() != parent) // parent already gone before prctl took effect
      _exit(1);
  });
}

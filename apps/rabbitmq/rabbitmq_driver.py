#!/usr/bin/env python3
"""rabbitmq_driver.py -- RabbitMQ broker + small publish/consume flow.

usage: rabbitmq_driver.py [amqp_port] [dist_port]

Starts an isolated rabbitmq-server node (own mnesia/log dir under the cwd,
one BEAM scheduler thread), waits for the AMQP port, declares a queue, publishes
four messages, consumes them, routes one message through a topic exchange, then
stops the node and prints a one-line summary.
"""
import os
import signal
import socket
import subprocess
import sys
import time

import pika


def wait_port(port, attempts=40000):
    # attempt-counted, not clock-counted: under a virtual clock the wall budget
    # of a time.time() loop ends after a few thousand syscalls
    for _ in range(attempts):
        s = socket.socket()
        s.settimeout(0.5)
        try:
            s.connect(("127.0.0.1", port))
            s.close()
            return True
        except OSError:
            s.close()
            time.sleep(0.25)
    return False


def kill_group(pid, sig):
    try:
        os.killpg(pid, sig)
    except ProcessLookupError:
        pass


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 5679
    dist = int(sys.argv[2]) if len(sys.argv) > 2 else port + 10000
    cwd = os.getcwd()

    env = dict(os.environ)
    env.update(
        {
            "RABBITMQ_NODENAME": "wb@localhost",
            "RABBITMQ_NODE_PORT": str(port),
            "RABBITMQ_DIST_PORT": str(dist),
            "RABBITMQ_MNESIA_BASE": os.path.join(cwd, "mnesia"),
            "RABBITMQ_LOG_BASE": os.path.join(cwd, "log"),
            "RABBITMQ_PID_FILE": os.path.join(cwd, "rabbit.pid"),
            "RABBITMQ_SERVER_ADDITIONAL_ERL_ARGS": "+S 1:1",
            "HOME": cwd,
        }
    )
    cookie = os.path.join(cwd, ".erlang.cookie")
    if not os.path.exists(cookie):
        with open(cookie, "w") as f:
            f.write("wbcookie")
        os.chmod(cookie, 0o600)

    # vm_memory_calculation_strategy: the default `rss` reads
    # /proc/<os:getpid()>/statm, which fails under a virtualised PID.
    with open(os.path.join(cwd, "rabbitmq.conf"), "w") as f:
        f.write("vm_memory_calculation_strategy = allocated\n")
        f.write("log.console.level = warning\n")
    env["RABBITMQ_CONFIG_FILE"] = os.path.join(cwd, "rabbitmq.conf")

    broker = subprocess.Popen(
        ["/usr/sbin/rabbitmq-server"],
        env=env,
        cwd=cwd,
        start_new_session=True,
        stdout=open(os.path.join(cwd, "broker.out"), "ab"),
        stderr=subprocess.STDOUT,
    )

    if not wait_port(port):
        print("BROKER_TIMEOUT port=%d" % port)
        kill_group(broker.pid, signal.SIGKILL)
        return 3

    creds = pika.PlainCredentials("guest", "guest")
    conn = pika.BlockingConnection(
        pika.ConnectionParameters("127.0.0.1", port, "/", creds)
    )
    ch = conn.channel()

    ch.queue_declare(queue="wbq", durable=False)
    replies = 0
    for i in range(4):
        ch.basic_publish(
            exchange="",
            routing_key="wbq",
            body=("msg-%d" % i).encode(),
            properties=pika.BasicProperties(delivery_mode=1),
        )
    for i in range(4):
        method, _props, body = ch.basic_get(queue="wbq", auto_ack=False)
        if method is None:
            print("GET %d none" % i)
            continue
        ch.basic_ack(method.delivery_tag)
        replies += 1
        print("GET %d %s" % (i, body.decode()))

    ch.exchange_declare(exchange="wbex", exchange_type="topic")
    ch.queue_declare(queue="wbq.topic", durable=False)
    ch.queue_bind(queue="wbq.topic", exchange="wbex", routing_key="a.*")
    ch.basic_publish(exchange="wbex", routing_key="a.b", body=b"routed-1")
    method, _props, body = ch.basic_get(queue="wbq.topic", auto_ack=True)
    print("TOPIC %s" % (body.decode() if body else "none"))
    if body:
        replies += 1

    conn.close()

    kill_group(broker.pid, signal.SIGTERM)
    try:
        broker.wait(timeout=30)
    except subprocess.TimeoutExpired:
        kill_group(broker.pid, signal.SIGKILL)
        broker.wait()

    print(
        "rabbitmq_replies=%d exit=%d" % (replies, broker.returncode or 0)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())

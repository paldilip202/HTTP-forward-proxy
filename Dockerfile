FROM ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake gdb valgrind git curl ca-certificates \
    netcat-openbsd libssl-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
CMD ["bash"]
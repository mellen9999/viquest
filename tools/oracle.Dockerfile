# the answer key in a box, for when no machine with nvim is in reach: the same nvim release that
# answered test/golden.txt, pinned by its checksum. a newer one lands the cursor elsewhere after an undo.
#   docker build --network host -t viquest-oracle -f tools/oracle.Dockerfile tools
#   VIQUEST_NVIM="docker run --rm -i --network none viquest-oracle nvim" tools/golden.sh
FROM archlinux:latest
RUN curl -sSfL -o /nvim.tgz https://github.com/neovim/neovim/releases/download/v0.12.2/nvim-linux-x86_64.tar.gz \
 && echo "31cf85945cb600d96cdf69f88bc68bec814acbff50863c5546adef3a1bcef260  /nvim.tgz" | sha256sum -c - \
 && tar xzf /nvim.tgz -C /opt && ln -s /opt/nvim-linux-x86_64/bin/nvim /usr/local/bin/nvim && rm /nvim.tgz

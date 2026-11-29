FROM espressif/idf:v5.5.1

USER root
RUN <<EOF
    apt-get update
    apt-get install -y \
        clang-format \
        libgl1 \
        locales \
        nodejs \
        npm \
        sudo \
        udev
    locale-gen en_US.UTF-8
    update-locale LANG=en_US.UTF-8
EOF

# CAD toolchain for mechanical/: build123d (same version as the mechanical
# workflow) and the OCP CAD Viewer bridge. It lives in its own virtual
# environment because every shell activates the ESP-IDF Python environment,
# whose pinned packages it must not disturb. Run the scripts with cad-python.
COPY mechanical/requirements.txt /tmp/mechanical-requirements.txt
RUN <<EOF
    python3 -m venv /opt/cad
    /opt/cad/bin/pip install --no-cache-dir -r /tmp/mechanical-requirements.txt ocp_vscode==4.3.0
    rm /tmp/mechanical-requirements.txt
    printf '#!/bin/sh\nexec /opt/cad/bin/python "$@"\n' > /usr/local/bin/cad-python
    chmod 0755 /usr/local/bin/cad-python
EOF

RUN <<EOF
    # Add user account to sudoers
    echo ubuntu ' ALL = NOPASSWD: ALL' > /etc/sudoers.d/ubuntu
    chmod 0440 /etc/sudoers.d/ubuntu
EOF

USER ubuntu

RUN echo "source /opt/esp/entrypoint.sh\nset +e" > ~/.bashrc

ENTRYPOINT ["/bin/bash", "-c"]
SHELL ["/bin/bash", "-c"]
CMD ["bin/bash"]

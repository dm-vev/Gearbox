FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1

RUN useradd --create-home --shell /usr/sbin/nologin bridge
WORKDIR /app

COPY gearbox_bridge.py /app/gearbox_bridge.py
RUN chmod 0755 /app/gearbox_bridge.py && chown -R bridge:bridge /app

USER bridge
EXPOSE 8443

HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
    CMD ["python3", "/app/gearbox_bridge.py", "--selftest"]

ENTRYPOINT ["python3", "/app/gearbox_bridge.py"]
CMD ["--selftest"]

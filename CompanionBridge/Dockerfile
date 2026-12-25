FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1

RUN useradd --create-home --shell /usr/sbin/nologin bridge && \
    pip install --no-cache-dir pillow
WORKDIR /app

COPY bridge_framing.py bridge_selftest.py cbor_codec.py telegram_gateway.py media_transcoder.py ai_proxy.py backup_store.py gearbox_bridge.py /app/
RUN chmod 0755 /app/gearbox_bridge.py && chown -R bridge:bridge /app

USER bridge
EXPOSE 8443

HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
    CMD ["python3", "/app/gearbox_bridge.py", "--selftest"]

ENTRYPOINT ["python3", "/app/gearbox_bridge.py"]
CMD ["--selftest"]

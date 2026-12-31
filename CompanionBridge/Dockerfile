FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    GBX_HOST=0.0.0.0 \
    GBX_PORT=8443 \
    GBX_HEALTH_HOST=0.0.0.0 \
    GBX_HEALTH_PORT=8444 \
    GBX_DATA_DIR=/data

RUN apt-get update && apt-get install -y --no-install-recommends openssl && \
    rm -rf /var/lib/apt/lists/* && \
    useradd --create-home --shell /usr/sbin/nologin bridge && \
    pip install --no-cache-dir pillow telethon && \
    mkdir -p /app /data /certs && chown -R bridge:bridge /app /data /certs

WORKDIR /app

COPY bridge_framing.py bridge_selftest.py cbor_codec.py telegram_gateway.py telegram_telethon.py mail_relay.py rss_fetcher.py media_transcoder.py ai_proxy.py backup_store.py gearbox_bridge.py /app/
RUN chmod 0755 /app/gearbox_bridge.py && chown -R bridge:bridge /app

USER bridge
EXPOSE 8443 8444

HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
    CMD ["python3", "-c", "import os, urllib.request, sys; p=os.environ.get('GBX_HEALTH_PORT','8444'); urllib.request.urlopen(f'http://127.0.0.1:{p}/healthz', timeout=3).read()"]

ENTRYPOINT ["python3", "/app/gearbox_bridge.py"]
CMD []

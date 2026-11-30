FROM public.ecr.aws/docker/library/python:3.13-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates ffmpeg tzdata \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --system roamer \
    && useradd --system --gid roamer --no-create-home roamer \
    && install -d -o roamer -g roamer /data/catalog /var/lib/pixel-roamer

WORKDIR /app
ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
COPY tools/ tools/
COPY --chown=roamer:roamer assets/ assets/
COPY simulator/ simulator/
USER roamer

EXPOSE 8767
HEALTHCHECK --interval=30s --timeout=5s --start-period=15s \
    CMD ["python3", "-c", "import os,urllib.request; h=os.environ.get('BIND') or '0.0.0.0'; h={'0.0.0.0':'127.0.0.1','::':'::1'}.get(h,h); h=f'[{h}]' if ':' in h else h; urllib.request.build_opener(urllib.request.ProxyHandler({})).open(f'http://{h}:{os.environ.get(\"PORT\") or \"8767\"}/api/device/random',timeout=3).close()"]
ENTRYPOINT ["/bin/sh", "/app/tools/pve/entrypoint.sh"]

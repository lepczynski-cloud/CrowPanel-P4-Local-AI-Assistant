FROM python:3.12-slim-bookworm
RUN apt-get update && apt-get install -y --no-install-recommends ffmpeg \
 && rm -rf /var/lib/apt/lists/* \
 && pip install --no-cache-dir 'Pillow>=11.3,<13' 'smbprotocol>=1.15,<2'
WORKDIR /app
COPY server.py /app/server.py
USER 65534:65534
EXPOSE 8090
CMD ["python","-u","/app/server.py"]

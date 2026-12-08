FROM python:3.12-slim

# Lo script usa solo la libreria standard: nessuna dipendenza da installare.
ENV PYTHONUNBUFFERED=1 \
    TALLY_STORE=/data/tally_devices.json

# Utente non root; /data e' dove viene salvato l'elenco dei tally (volume)
RUN useradd --system --uid 1000 tally \
    && mkdir /data \
    && chown tally /data

WORKDIR /app
COPY main.py .

USER tally
VOLUME /data

# La pagina e' su http://<indirizzo-della-macchina>:8080
ENTRYPOINT ["python", "main.py"]
CMD ["--no-browser", "--host", "0.0.0.0", "--port", "8080"]
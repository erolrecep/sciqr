FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    SCIQR_HOST=0.0.0.0 \
    SCIQR_PORT=7860 \
    UPLOAD_FOLDER=/tmp/sciqr_uploads

RUN apt-get update && \
    apt-get install -y --no-install-recommends gcc libc6-dev make && \
    rm -rf /var/lib/apt/lists/*

# Non-root user required by Hugging Face Spaces
RUN useradd -m -u 1000 user
WORKDIR /app

COPY Makefile pyproject.toml ./
COPY c ./c
COPY python ./python

RUN make all && \
    pip install --no-cache-dir "flask>=3.0" "pillow>=10.0" "gunicorn>=22.0" . && \
    mkdir -p /tmp/sciqr_uploads && \
    chown -R user:user /app /tmp/sciqr_uploads

USER user
EXPOSE 7860

CMD ["gunicorn", "--bind", "0.0.0.0:7860", "--workers", "2", "--threads", "4", "--timeout", "60", "sciqr.web:create_app()"]

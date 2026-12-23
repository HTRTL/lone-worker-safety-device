FROM python:3.12-slim
WORKDIR /app
COPY app/ /app/
ENV PYTHONUNBUFFERED=1 DB_PATH=/data/operations.sqlite3
EXPOSE 8080 8443
CMD ["python", "server.py"]

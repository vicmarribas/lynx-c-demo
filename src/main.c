/*
 * Lynx demo: tiny HTTP microservice in plain C, traced with the
 * dd-trace-cpp C binding (https://github.com/DataDog/dd-trace-cpp/tree/main/binding/c).
 *
 * Endpoints:
 *   GET /health  -> 200 ok
 *   GET /orders  -> 200, simulates a DB query (child span)
 *   GET /slow    -> 200, ~1.5s latency (shows up as a slow resource in APM)
 *   GET /error   -> 500, span marked as error
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <datadog/c/tracer.h>

#define PORT_DEFAULT 8080
#define BUF_SIZE 8192

static dd_tracer_t *g_tracer = NULL;

/* Headers of the request being handled by this thread, used by the
 * context-read callback (the C binding callback has no user-data pointer). */
static __thread const char *t_headers = NULL;

static void sleep_ms(long ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

/* Case-insensitive lookup of a header value inside the raw request headers. */
static const char *read_header(const char *key) {
  static __thread char value[512];
  if (!t_headers || !key) return NULL;
  size_t klen = strlen(key);
  const char *p = t_headers;
  while (*p) {
    const char *eol = strstr(p, "\r\n");
    if (!eol) break;
    if ((size_t)(eol - p) > klen && p[klen] == ':' &&
        strncasecmp(p, key, klen) == 0) {
      const char *v = p + klen + 1;
      while (v < eol && (*v == ' ' || *v == '\t')) v++;
      size_t n = (size_t)(eol - v);
      if (n >= sizeof value) n = sizeof value - 1;
      memcpy(value, v, n);
      value[n] = '\0';
      return value;
    }
    p = eol + 2;
  }
  return NULL;
}

static void send_response(int fd, int status, const char *reason,
                          const char *body) {
  char out[1024];
  int n = snprintf(out, sizeof out,
                   "HTTP/1.1 %d %s\r\nContent-Type: text/plain\r\n"
                   "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                   status, reason, strlen(body), body);
  if (n > 0) (void)!write(fd, out, (size_t)n);
}

/* Simulated work with a child span, so traces show a real hierarchy. */
static void fake_db_query(dd_span_t *parent, const char *sql, long ms) {
  dd_span_options_t o = {0};
  o.name = "db.query";
  o.resource = sql;
  o.service = "lynx-orders-db";
  o.service_type = "sql";
  o.start_time_ns = DD_TRACE_CURRENT_TIME;
  dd_span_t *child = dd_span_create_child(parent, o);
  dd_span_set_tag(child, "db.system", "postgresql");
  sleep_ms(ms);
  dd_span_finish(child);
  dd_span_free(child);
}

static void *handle_client(void *arg) {
  int fd = (int)(intptr_t)arg;
  char buf[BUF_SIZE];
  ssize_t len = read(fd, buf, sizeof buf - 1);
  if (len <= 0) {
    close(fd);
    return NULL;
  }
  buf[len] = '\0';

  char method[16] = {0}, path[256] = {0};
  if (sscanf(buf, "%15s %255s", method, path) != 2) {
    send_response(fd, 400, "Bad Request", "bad request\n");
    close(fd);
    return NULL;
  }
  const char *hdrs = strstr(buf, "\r\n");
  t_headers = hdrs ? hdrs + 2 : "";

  char resource[300];
  snprintf(resource, sizeof resource, "%s %s", method, path);

  /* Continue an incoming distributed trace if headers are present,
   * otherwise start a new root span. */
  dd_span_options_t opts = {0};
  opts.name = "http.request";
  opts.resource = resource;
  opts.service_type = "web";
  opts.start_time_ns = DD_TRACE_CURRENT_TIME;
  dd_span_t *span = dd_tracer_extract_or_create_span(g_tracer, read_header, opts);
  dd_span_set_tag(span, "http.method", method);
  dd_span_set_tag(span, "http.url", path);
  dd_span_set_tag(span, "customer", "lynx");

  int status = 200;
  if (strcmp(path, "/health") == 0) {
    send_response(fd, 200, "OK", "ok\n");
  } else if (strcmp(path, "/orders") == 0) {
    fake_db_query(span, "SELECT * FROM orders WHERE status = 'open'", 40 + rand() % 60);
    send_response(fd, 200, "OK", "[{\"id\":1,\"item\":\"widget\"},{\"id\":2,\"item\":\"gadget\"}]\n");
  } else if (strcmp(path, "/slow") == 0) {
    fake_db_query(span, "SELECT * FROM orders o JOIN items i ON i.order_id = o.id", 1500);
    send_response(fd, 200, "OK", "slow but done\n");
  } else if (strcmp(path, "/error") == 0) {
    status = 500;
    dd_span_set_error(span, 1);
    dd_span_set_error_message(span, "simulated failure: payment gateway timeout");
    dd_span_set_tag(span, "error.type", "PaymentGatewayTimeout");
    send_response(fd, 500, "Internal Server Error", "boom\n");
  } else {
    status = 404;
    send_response(fd, 404, "Not Found", "not found\n");
  }

  char code[8];
  snprintf(code, sizeof code, "%d", status);
  dd_span_set_tag(span, "http.status_code", code);
  dd_span_finish(span);
  dd_span_free(span);

  close(fd);
  return NULL;
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  srand((unsigned)time(NULL));

  const char *svc = getenv("DD_SERVICE");
  const char *env = getenv("DD_ENV");
  const char *ver = getenv("DD_VERSION");
  const char *url = getenv("DD_TRACE_AGENT_URL");
  const char *port_s = getenv("PORT");
  int port = port_s ? atoi(port_s) : PORT_DEFAULT;

  dd_conf_t *conf = dd_tracer_conf_new();
  dd_tracer_conf_set(conf, DD_OPT_SERVICE_NAME, svc ? svc : "lynx-c-demo");
  dd_tracer_conf_set(conf, DD_OPT_ENV, env ? env : "demo");
  dd_tracer_conf_set(conf, DD_OPT_VERSION, ver ? ver : "1.0.0");
  dd_tracer_conf_set(conf, DD_OPT_AGENT_URL, url ? url : "http://localhost:8126");

  dd_error_t err;
  g_tracer = dd_tracer_new(conf, &err);
  dd_tracer_conf_free(conf);
  if (!g_tracer) {
    fprintf(stderr, "tracer init failed: %s\n", err.message);
    return 1;
  }

  int srv = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in addr = {0};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons((uint16_t)port);
  if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0 || listen(srv, 64) < 0) {
    perror("bind/listen");
    return 1;
  }
  printf("lynx-c-demo listening on :%d (traces -> %s)\n", port,
         url ? url : "http://localhost:8126");

  for (;;) {
    int fd = accept(srv, NULL, NULL);
    if (fd < 0) {
      if (errno == EINTR) continue;
      perror("accept");
      break;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, handle_client, (void *)(intptr_t)fd) == 0)
      pthread_detach(th);
    else
      close(fd);
  }
  dd_tracer_free(g_tracer);
  return 0;
}

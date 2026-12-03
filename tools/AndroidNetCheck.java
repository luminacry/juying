import com.sun.net.httpserver.HttpExchange;
import com.sun.net.httpserver.HttpServer;
import dev.aino.bridge.AinoNet;

import java.io.IOException;
import java.net.InetSocketAddress;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

/** 本地 HTTP 服务验证真实 Java 网络桥，无需外部站点或设备。 */
public final class AndroidNetCheck {
    private static void require(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    private static void reply(HttpExchange exchange, int status, byte[] body) throws IOException {
        exchange.sendResponseHeaders(status, body.length);
        try (java.io.OutputStream out = exchange.getResponseBody()) {
            out.write(body);
        }
    }

    private static void checkText(AinoNet.TextResponse response, String text) {
        require(response.status == 200, "HTTP status: " + response.status + " " + response.error);
        require(response.error.isEmpty(), response.error);
        require(response.body != null, "missing body");
        require(new String(response.body, StandardCharsets.UTF_8).equals(text), "UTF-8 text mismatch");
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 1 && args[0].equals("--live")) {
            String endpoint = "https://m.douban.com/rexxar/api/v2/subject_collection/";
            for (String collection : new String[]{"tv_hot", "movie_latest", "tv_animation",
                                                  "tv_variety_show", "tv_documentary"}) {
                AinoNet.TextResponse response = AinoNet.getText(
                        endpoint + collection + "/items?start=0&count=3&loc_id=108288",
                        15000, "https://m.douban.com/");
                require(response.status == 200 && response.error.isEmpty() && response.body != null,
                        collection + ": " + response.status + " " + response.error);
                String text = new String(response.body, StandardCharsets.UTF_8);
                require(text.contains("subject_collection_items") && text.contains("\"title\""),
                        collection + ": missing film titles");
                System.out.println("PASS live collection " + collection);
            }
            return;
        }

        final String json = "{\"title\":\"影片名称🎬\",\"year\":2026}";
        final String referer = "https://m.douban.com/";
        HttpServer server = HttpServer.create(new InetSocketAddress("127.0.0.1", 0), 0);
        ExecutorService threads = Executors.newCachedThreadPool();
        server.setExecutor(threads);
        server.createContext("/catalog", exchange -> {
            if (!referer.equals(exchange.getRequestHeaders().getFirst("Referer"))) {
                reply(exchange, 400, "missing referer".getBytes(StandardCharsets.UTF_8));
                return;
            }
            reply(exchange, 200, json.getBytes(StandardCharsets.UTF_8));
        });
        server.createContext("/redirect", exchange -> {
            exchange.getResponseHeaders().set("Location", "/catalog");
            exchange.sendResponseHeaders(302, -1);
            exchange.close();
        });
        server.createContext("/gbk", exchange -> reply(exchange, 200,
                "{\"title\":\"中文片名\"}".getBytes(Charset.forName("GB18030"))));
        server.createContext("/missing", exchange -> reply(exchange, 404,
                "not found".getBytes(StandardCharsets.UTF_8)));
        server.createContext("/empty", exchange -> {
            exchange.sendResponseHeaders(200, -1);
            exchange.close();
        });
        server.createContext("/slow", exchange -> {
            try {
                Thread.sleep(800);
                reply(exchange, 200, json.getBytes(StandardCharsets.UTF_8));
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            } finally {
                exchange.close();
            }
        });
        server.start();
        String base = "http://127.0.0.1:" + server.getAddress().getPort();
        try {
            AinoNet.TextResponse rejected = AinoNet.getText(base + "/catalog", 1000, "");
            require(rejected.status == 400 && rejected.body == null && rejected.error.contains("400"),
                    "must preserve missing Referer failure");
            checkText(AinoNet.getText(base + "/catalog", 1000, referer), json);
            checkText(AinoNet.getText(base + "/redirect", 1000, referer), json);
            checkText(AinoNet.getText(base + "/gbk", 1000, ""), "{\"title\":\"中文片名\"}");
            AinoNet.TextResponse missing = AinoNet.getText(base + "/missing", 1000, referer);
            require(missing.status == 404 && missing.error.contains("404"), "lost HTTP 404");
            AinoNet.TextResponse empty = AinoNet.getText(base + "/empty", 1000, "");
            require(empty.status == 200 && !empty.error.isEmpty(), "empty response must fail");
            AinoNet.TextResponse slow = AinoNet.getText(base + "/slow", 100, "");
            require(slow.body == null && slow.error.contains("Timeout"), "caller timeout ignored");
            List<Future<?>> requests = new ArrayList<>();
            for (int i = 0; i < 12; ++i) {
                requests.add(threads.submit(() -> checkText(AinoNet.getText(base + "/catalog", 2000, referer), json)));
            }
            for (Future<?> request : requests) request.get();
            System.out.println("PASS Android text bridge: Referer, HTTP status, redirect, UTF-8, GB18030, empty body, timeout, 12 concurrent requests");
        } finally {
            server.stop(0);
            threads.shutdownNow();
        }
    }
}

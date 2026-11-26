# La versión sin giroscopio (make fm-sin-giro) sirve la página de
# web_sin_giro/: los archivos se llaman igual, así servidor.c no cambia.
if(SIN_GIRO)
    set(web "../../web_sin_giro")
else()
    set(web "../../web")
endif()

idf_component_register(
    SRCS "red.c" "servidor.c" "protocolo.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES estado esp_wifi esp_netif esp_event esp_http_server esp_hw_support
    EMBED_TXTFILES "${web}/index.html"
                   "${web}/app.js"
                   "${web}/estilo.css"
)

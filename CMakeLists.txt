cmake_minimum_required(VERSION 3.16)
# La carte visee : -DBOARD=isno-super (ESP32-S3) ou -DBOARD=m5-atom-lite (ESP32).
# Chacune a sa cible IDF : voir README, « Construire ».
set(BOARD "isno-super" CACHE STRING "carte visee : boards/<BOARD>.json")
# L'image servie par le hub : -DVARIANT=client borne l'emission (variants/client.json). Vide : aucune limite de duree.
set(VARIANT "" CACHE STRING "variante : variants/<VARIANT>.json, ou vide")
set(PROJECT_VER "0.2.0")  # version au boot / app descriptor ; bumper a chaque release
if(VARIANT)
    string(APPEND PROJECT_VER "-${VARIANT}")   # les deux images ne doivent jamais se confondre, meme renommees
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(openrftest)

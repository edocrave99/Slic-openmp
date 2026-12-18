# Versione minima di CMake richiesta per leggere questo file (3.21 serve anche per i preset).
cmake_minimum_required(VERSION 3.21)
# Nome del progetto e linguaggio usato (solo C++).
project(slic_openmp LANGUAGES CXX)

# Standard C++ da usare: C++17 (serve per std::clamp).
set(CMAKE_CXX_STANDARD 17)
# Se il compilatore non supporta C++17 la configurazione fallisce, invece di ripiegare su uno standard più vecchio.
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Se non è stato scelto un profilo (Debug/Release), usa Release (ottimizzato).
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ----------------------------------------------------------------------------
# SANITIZER (come nelle slide del corso). Vuoto = nessun sanitizer: è la build per le MISURE.
# Una build separata (cartella diversa) per ogni strumento, ad esempio:
#   cmake -S . -B build-tsan -DSANITIZE=thread
#   cmake -S . -B build-asan -DSANITIZE=address,undefined
# thread non si può combinare con address; undefined si combina con address.
# ----------------------------------------------------------------------------
set(SANITIZE "" CACHE STRING "Sanitizer da attivare: thread | address | undefined | address,undefined (vuoto = nessuno)")
# Elenco dei valori proposti dagli strumenti grafici (cmake-gui, ccmake).
set_property(CACHE SANITIZE PROPERTY STRINGS "" thread address undefined "address,undefined")
# Se è stato scelto un sanitizer...
if(SANITIZE)
  # ...il valore deve essere uno di quelli ammessi, altrimenti la configurazione si ferma.
  if(NOT SANITIZE MATCHES "^(thread|address|undefined|address,undefined)$")
    message(FATAL_ERROR "SANITIZE=${SANITIZE} non valido: usa thread, address, undefined oppure address,undefined")
  endif()
  # Opzioni di compilazione: -g (file e riga nei report), -O1 (velocità tollerabile; sostituisce
  # il -O3 della Release), -fno-omit-frame-pointer (permette di ricostruire le chiamate).
  add_compile_options(-fsanitize=${SANITIZE} -g -O1 -fno-omit-frame-pointer)
  # Il flag va dato anche al linker: se manca, il programma si costruisce, gira e non segnala nulla.
  add_link_options(-fsanitize=${SANITIZE})
  # Avviso: queste build servono a verificare la correttezza, non a misurare i tempi.
  message(STATUS "Sanitizer attivo: ${SANITIZE} (build per la verifica: NON usarla per le misure)")
  # TSan con OpenMP: serve clang con libomp e Archer, altrimenti ci sono falsi positivi.
  if(SANITIZE STREQUAL "thread")
    if(APPLE)
      message(WARNING "TSan + OpenMP su macOS: il libomp di Homebrew non ha Archer, quindi ci saranno falsi positivi. Controlla il codice OpenMP su Linux (VM, container, macchina del laboratorio).")
    elseif(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      message(WARNING "TSan + OpenMP con ${CMAKE_CXX_COMPILER_ID}: libgomp non ha Archer, quindi ci saranno falsi positivi. Usa clang++ (preset tsan-clang).")
    endif()
  endif()
endif()

# Su Mac con chip Apple, Homebrew installa le librerie in /opt/homebrew: lo aggiungiamo ai
# percorsi di ricerca, così CMake trova SDL2 senza altre opzioni.
if(APPLE AND EXISTS /opt/homebrew)
  list(APPEND CMAKE_PREFIX_PATH /opt/homebrew)
endif()
# Sempre su Mac: se libomp (keg-only di Homebrew) è installata e l'utente non ha già indicato
# OpenMP_ROOT, lo impostiamo noi. Così i preset funzionano senza opzioni extra.
if(APPLE AND NOT DEFINED OpenMP_ROOT AND EXISTS /opt/homebrew/opt/libomp)
  set(OpenMP_ROOT /opt/homebrew/opt/libomp)
endif()

# Cerca OpenMP nel sistema; REQUIRED = errore se non lo trova.
find_package(OpenMP REQUIRED)
# Cerca SDL2 (libreria per la finestra). QUIET = niente errore se manca: è opzionale.
find_package(SDL2 QUIET)

# Crea l'eseguibile "slic" a partire dai file sorgente .cpp (gli header non vanno elencati).
add_executable(slic src/main.cpp src/slic.cpp src/slic_omp.cpp src/viewer.cpp)
# Cartella in cui il compilatore cerca gli header del progetto (PRIVATE = vale solo per questo eseguibile).
target_include_directories(slic PRIVATE src)
# Cartella delle librerie esterne; SYSTEM fa sì che i warning di stb vengano ignorati.
target_include_directories(slic SYSTEM PRIVATE third_party)
# Collega OpenMP all'eseguibile (aggiunge flag di compilazione e librerie).
target_link_libraries(slic PRIVATE OpenMP::OpenMP_CXX)

# Percorso assoluto della cartella images/ del progetto, passato al programma come costante:
# così si può scrivere solo il nome del file invece del percorso completo.
target_compile_definitions(slic PRIVATE SLIC_IMAGE_DIR="${CMAKE_SOURCE_DIR}/images")

# Visualizzazione a finestra: si abilita solo se SDL2 è stata trovata.
if(SDL2_FOUND)
  # Con le versioni recenti di SDL2 esiste il target SDL2::SDL2, che porta con sé include e librerie.
  if(TARGET SDL2::SDL2)
    target_link_libraries(slic PRIVATE SDL2::SDL2)
  else()
    # Versioni più vecchie: si usano le variabili classiche.
    target_include_directories(slic PRIVATE ${SDL2_INCLUDE_DIRS})
    target_link_libraries(slic PRIVATE ${SDL2_LIBRARIES})
  endif()
  # Questa definizione fa compilare in viewer.cpp la versione con la finestra.
  target_compile_definitions(slic PRIVATE SLIC_HAS_VIEWER)
  message(STATUS "SDL2 trovata: l'opzione --show e' disponibile")
else()
  message(STATUS "SDL2 non trovata: --show non sara' disponibile (brew install sdl2)")
endif()

# Opzioni di compilazione comuni a tutte le build:
#   -g                     informazioni di debug, utili a profiler e sanitizer
#   -Wall -Wextra          più avvisi del compilatore
#   -fno-omit-frame-pointer mantiene il frame pointer, così i profiler ricostruiscono le chiamate
#   -fno-math-errno        sqrt non imposta errno: permette di vettorizzarla
target_compile_options(slic PRIVATE -g -Wall -Wextra -fno-omit-frame-pointer -fno-math-errno)
# -O3 (ottimizzazione massima, con vettorizzazione automatica) solo senza sanitizer:
# con un sanitizer si usa il -O1 impostato sopra.
if(NOT SANITIZE)
  target_compile_options(slic PRIVATE -O3)
endif()

# ----------------------------------------------------------------------------
# TEST (ctest). Ogni test lancia il programma: se termina con un codice diverso da 0 il test
# fallisce. Quindi fallisce anche se un sanitizer segnala un problema (exit code 66 per TSan,
# 1 per ASan) o se --verify trova differenze rispetto alla versione sequenziale (exit code 2).
#
# I test NON misurano i tempi: verificano che OGNI configurazione che useremo negli esperimenti
# del report (thread, scheduling, chunk, tile, parametri) dia lo stesso risultato della sequenziale.
# Si generano da soli, e il numero di thread dipende dai core della macchina.
# ----------------------------------------------------------------------------
# Attiva il supporto a ctest.
enable_testing()

# Immagine usata dai test (deve stare nella cartella images/). Si può cambiare senza modificare questo file:
#   cmake --preset asan-ubsan -DSLIC_TEST_IMAGE=esempio.jpg
set(SLIC_TEST_IMAGE esempio_sintetico.png CACHE STRING "Nome (in images/) dell'immagine usata dai test")
# Se il file non c'è, lo si segnala subito (altrimenti ogni test fallirebbe con "can't fopen").
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/images/${SLIC_TEST_IMAGE}")
  message(WARNING "L'immagine dei test images/${SLIC_TEST_IMAGE} non esiste: i test falliranno. Copia lì esempio_sintetico.png oppure usa -DSLIC_TEST_IMAGE=<nome di un file in images/>.")
endif()

# ---------------- numero di core della macchina ----------------
# Core fisici: 0 = rilevati automaticamente. Si può forzare (-DSLIC_CORES=15) per simulare un'altra macchina.
set(SLIC_CORES 0 CACHE STRING "Core fisici della macchina (0 = rilevati automaticamente)")
# Numero di core di ciascun tipo (solo Apple Silicon, ad esempio 5 e 10): servono per scegliere i thread.
set(SLIC_CORE_CLASSES "")
# Se il numero di core non è stato imposto a mano, lo si rileva.
if(SLIC_CORES LESS 1)
  set(SLIC_DETECTED 0)
  if(APPLE)
    # Su macOS si chiede direttamente al sistema: core fisici totali...
    execute_process(COMMAND sysctl -n hw.physicalcpu OUTPUT_VARIABLE SLIC_DETECTED RESULT_VARIABLE SLIC_RC
                    ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT SLIC_RC EQUAL 0)
      set(SLIC_DETECTED 0)
    endif()
    # ...e quanti ce ne sono per ogni livello di prestazioni (livello 0 = i più potenti).
    foreach(LEVEL 0 1 2)
      execute_process(COMMAND sysctl -n hw.perflevel${LEVEL}.physicalcpu OUTPUT_VARIABLE SLIC_LEVEL_CORES
                      RESULT_VARIABLE SLIC_RC ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
      if(SLIC_RC EQUAL 0 AND SLIC_LEVEL_CORES GREATER 0)
        list(APPEND SLIC_CORE_CLASSES ${SLIC_LEVEL_CORES})
      endif()
    endforeach()
  endif()
  # Altrimenti (o se sysctl non ha risposto) si usa la richiesta generica di CMake: core fisici...
  if(NOT SLIC_DETECTED OR SLIC_DETECTED LESS 1)
    cmake_host_system_information(RESULT SLIC_DETECTED QUERY NUMBER_OF_PHYSICAL_CORES)
  endif()
  # ...poi core logici...
  if(NOT SLIC_DETECTED OR SLIC_DETECTED LESS 1)
    cmake_host_system_information(RESULT SLIC_DETECTED QUERY NUMBER_OF_LOGICAL_CORES)
  endif()
  # ...e in ultima istanza un valore di riserva.
  if(NOT SLIC_DETECTED OR SLIC_DETECTED LESS 1)
    set(SLIC_DETECTED 4)
  endif()
  set(SLIC_CORES ${SLIC_DETECTED})
endif()

# ---------------- elenco dei numeri di thread ----------------
# Potenze di 2 (1, 2, 4, 8, ...) fino al doppio dei core fisici, come chiede la traccia.
math(EXPR SLIC_MAX_THREADS "2 * ${SLIC_CORES}")
set(SLIC_THREAD_LIST 1)
set(SLIC_T 2)
while(SLIC_T LESS_EQUAL SLIC_MAX_THREADS)
  list(APPEND SLIC_THREAD_LIST ${SLIC_T})
  math(EXPR SLIC_T "${SLIC_T} * 2")
endwhile()
# In più: tutti i core fisici, il doppio (più thread dei core) e, su Apple Silicon, il numero di core
# di ogni tipo (ad esempio 5 e 10): sono i punti in cui ci aspettiamo cambi di comportamento.
list(APPEND SLIC_THREAD_LIST ${SLIC_CORES} ${SLIC_MAX_THREADS} ${SLIC_CORE_CLASSES})
# Toglie i doppioni e ordina in modo numerico.
list(REMOVE_DUPLICATES SLIC_THREAD_LIST)
list(SORT SLIC_THREAD_LIST COMPARE NATURAL)
message(STATUS "Test: ${SLIC_CORES} core fisici, thread provati: ${SLIC_THREAD_LIST}")

# ---------------- definizione dei test ----------------
# Argomenti di base: immagine, K, m, iterazioni.
set(SLIC_BASE ${SLIC_TEST_IMAGE} 1000 10 10)
# Funzione che crea un test OpenMP: nome, etichetta (per lanciare gruppi di test con ctest -L) e
# argomenti del programma; aggiunge sempre --version omp e --verify.
function(slic_add_omp_test name label)
  # ${ARGN} = tutti gli argomenti dopo "name" e "label".
  add_test(NAME ${name} COMMAND slic ${ARGN} --version omp --verify)
  # Etichetta del gruppo e tempo massimo (secondi) prima di considerare il test bloccato.
  set_tests_properties(${name} PROPERTIES LABELS "${label}" TIMEOUT 300)
endfunction()

# Versione sequenziale da sola (riferimento).
add_test(NAME seq COMMAND slic ${SLIC_BASE})
set_tests_properties(seq PROPERTIES LABELS "baseline" TIMEOUT 300)

# Esperimento "numero di thread" (strong scaling): un test per ogni numero di thread dell'elenco.
foreach(T IN LISTS SLIC_THREAD_LIST)
  slic_add_omp_test(scaling_t${T} scaling ${SLIC_BASE} --threads ${T})
endforeach()

# Esperimento "scheduling e chunk": static, dynamic e guided con vari chunk (0 = predefinito), a tutti i core.
foreach(S static dynamic guided)
  foreach(C 0 1 4 16 64)
    slic_add_omp_test(sched_${S}_c${C} schedule ${SLIC_BASE} --threads ${SLIC_CORES} --schedule ${S} --chunk ${C})
  endforeach()
endforeach()
# Scheduling lasciato scegliere al runtime.
slic_add_omp_test(sched_auto schedule ${SLIC_BASE} --threads ${SLIC_CORES} --schedule auto)

# Esperimento "dimensione dei tile" (0 = passo S della griglia); 33 non divide l'immagine: tile di bordo più piccoli.
foreach(TL 8 16 33 64 128 0)
  slic_add_omp_test(tile_${TL} tile ${SLIC_BASE} --threads ${SLIC_CORES} --tile ${TL})
endforeach()

# Parametri dell'algoritmo: pochi e molti superpixel, compattezza bassa e alta, poche e molte iterazioni.
slic_add_omp_test(param_K100 params ${SLIC_TEST_IMAGE} 100 10 10 --threads ${SLIC_CORES})
slic_add_omp_test(param_K5000 params ${SLIC_TEST_IMAGE} 5000 10 10 --threads ${SLIC_CORES})
slic_add_omp_test(param_m1 params ${SLIC_TEST_IMAGE} 1000 1 10 --threads ${SLIC_CORES})
slic_add_omp_test(param_m20 params ${SLIC_TEST_IMAGE} 1000 20 10 --threads ${SLIC_CORES})
slic_add_omp_test(param_it1 params ${SLIC_TEST_IMAGE} 1000 10 1 --threads ${SLIC_CORES})
slic_add_omp_test(param_it30 params ${SLIC_TEST_IMAGE} 1000 10 30 --threads ${SLIC_CORES})

# ---------------- ambiente dei test con i sanitizer ----------------
if(SANITIZE)
  # UBSan di norma segnala e continua (exit code 0): con halt_on_error=1 si ferma con un errore.
  set(SLIC_TEST_ENV "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
  # TSan: si ferma al primo problema.
  if(SANITIZE STREQUAL "thread")
    set(SLIC_TSAN_OPTIONS "halt_on_error=1")
    # Archer (parte di LLVM) dice a TSan dove OpenMP si sincronizza: serve clang con libomp, su Linux.
    set(ARCHER_LIBRARY "" CACHE FILEPATH "Percorso di libarcher.so (solo TSan con clang su Linux)")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      # Se il percorso non è stato dato, lo cerca nelle installazioni di LLVM (si prende la più recente).
      if(NOT ARCHER_LIBRARY)
        file(GLOB SLIC_ARCHER_FOUND /usr/lib/llvm-*/lib/libarcher.so)
        if(SLIC_ARCHER_FOUND)
          list(SORT SLIC_ARCHER_FOUND)
          list(GET SLIC_ARCHER_FOUND -1 SLIC_ARCHER_BEST)
          set(ARCHER_LIBRARY "${SLIC_ARCHER_BEST}")
        endif()
      endif()
      if(ARCHER_LIBRARY)
        # OMP_TOOL_LIBRARIES carica Archer; ignore_noninstrumented_modules=1 è richiesto da Archer.
        list(APPEND SLIC_TEST_ENV "OMP_TOOL_LIBRARIES=${ARCHER_LIBRARY}")
        set(SLIC_TSAN_OPTIONS "${SLIC_TSAN_OPTIONS}:ignore_noninstrumented_modules=1")
        message(STATUS "TSan: Archer trovata in ${ARCHER_LIBRARY}")
      else()
        message(WARNING "libarcher.so non trovata (Linux: pacchetti clang e libomp-dev): TSan darà falsi positivi con OpenMP. Si può indicare con -DARCHER_LIBRARY=<percorso>.")
      endif()
    endif()
    list(APPEND SLIC_TEST_ENV "TSAN_OPTIONS=${SLIC_TSAN_OPTIONS}")
  endif()
  # Applica l'ambiente a TUTTI i test definiti sopra: si legge l'elenco dalla cartella, quindi un test
  # nuovo lo riceve da solo (non c'è più un elenco da tenere aggiornato a mano).
  get_property(SLIC_ALL_TESTS DIRECTORY PROPERTY TESTS)
  set_tests_properties(${SLIC_ALL_TESTS} PROPERTIES ENVIRONMENT "${SLIC_TEST_ENV}")
endif()

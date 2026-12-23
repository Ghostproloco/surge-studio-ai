#pragma once
// Las palabras que conoce SURGE PRODUCER. Solo datos: cómo se leen está en language_words.cpp. Todo va sin tildes y en minúsculas.
// Para que entienda una palabra nueva casi siempre basta con ponerla aquí, en la fila que le toca.

namespace surge::lang {

// Qué se quiere hacer (o qué pasa) con un verbo. Los que significan lo mismo van juntos.
enum class Do : unsigned char {
    None, Up, Down, Soften, Add, Want, Remove, Mute, Off, On, Make, Write, Take, Produce, Mix, Master, Fix, Clean, Hear, Check, Tell, Export, Save,
    Publish, Share, Go, Back, Play, Stop, Record, Repeat, Duplicate, Double, Mark, Name, Align, Quantize, Tune, Detune, Compare, Undo, Redo, Split,
    Open, Close, See, Compress, Equalize, Saturate, Move, Center, Widen, Level, Cut, Slice, Ready, Leave, Change, Convert, Try, Transpose, Import,
    Finish, Fade, Hit, Boom, Clash, Mask, Annoy, Harsh, Clear, Lack, Extra, Begin, Like, Shine, Breathe, Sing, Sound, Select, Stretch, Faster,
    Slower, Lengthen, Shorten, Reverse, Train, Join, Search, Help, Can, Other,
    Life   // lo que pasa en la vida: "ladra", "grito", "llueve". No manda nada, pero tampoco se puede pasar por alto
};

// Infinitivo, clase, raíces que cambian ("prueb" de probar) y formas sueltas. Las demás formas salen de una regla.
struct Verb {
    const char* infinitive;
    Do what;
    const char* roots = "";
    const char* forms = "";
};
inline constexpr Verb kVerbs[] = {
    {"subir", Do::Up}, {"aumentar", Do::Up}, {"levantar", Do::Up}, {"alzar", Do::Up}, {"elevar", Do::Up}, {"incrementar", Do::Up}, {"potenciar", Do::Up}, {"realzar", Do::Up},
    {"reforzar", Do::Up, "refuerz"}, {"destacar", Do::Up}, {"resaltar", Do::Up}, {"sobresalir", Do::Up, "sobresalg"}, {"acercar", Do::Up},
    {"bajar", Do::Down}, {"rebajar", Do::Down}, {"atenuar", Do::Down}, {"alejar", Do::Down}, {"aflojar", Do::Down}, {"relajar", Do::Down}, {"reducir", Do::Down, "reduzc"}, {"disminuir", Do::Down, "disminuy"}, {"agachar", Do::Down},
    {"suavizar", Do::Soften}, {"ablandar", Do::Soften}, {"domar", Do::Soften},
    {"poner", Do::Add, "pong pus pondr", "pon puesto puesta puestos"}, {"meter", Do::Add}, {"echar", Do::Add}, {"anadir", Do::Add}, {"agregar", Do::Add}, {"aplicar", Do::Add},
    {"colocar", Do::Add}, {"usar", Do::Add}, {"enchufar", Do::Add}, {"plantar", Do::Add}, {"incluir", Do::Add, "incluy"}, {"insertar", Do::Add}, {"incorporar", Do::Add}, {"sumar", Do::Add},
    {"dar", Do::Add, "", "da den dar dando dado"}, {"tirar", Do::Add},
    {"querer", Do::Want, "quier quis querr"}, {"necesitar", Do::Want}, {"desear", Do::Want}, {"preferir", Do::Want, "prefier"},
    {"quitar", Do::Remove}, {"eliminar", Do::Remove}, {"borrar", Do::Remove}, {"suprimir", Do::Remove}, {"retirar", Do::Remove}, {"desaparecer", Do::Remove, "desaparezc"},
    {"silenciar", Do::Mute}, {"mutear", Do::Mute}, {"callar", Do::Mute}, {"enmudecer", Do::Mute, "enmudezc"}, {"apagar", Do::Off}, {"desactivar", Do::Off},
    {"activar", Do::On}, {"encender", Do::On, "enciend"}, {"desmutear", Do::On}, {"desilenciar", Do::On}, {"reactivar", Do::On}, {"prender", Do::On},
    {"hacer", Do::Make, "hag hic har", "haz hecho hecha hechos hechas hace hacen haceme hacelo"}, {"crear", Do::Make}, {"montar", Do::Make}, {"armar", Do::Make}, {"inventar", Do::Make}, {"generar", Do::Make}, {"fabricar", Do::Make},
    {"componer", Do::Make, "compong compus", "compon compuesto"}, {"construir", Do::Make, "construy"}, {"improvisar", Do::Make}, {"escribir", Do::Write}, {"redactar", Do::Write}, {"transcribir", Do::Write}, {"anotar", Do::Write},
    {"sacar", Do::Take}, {"extraer", Do::Take, "extraig"}, {"producir", Do::Produce, "produzc produj"}, {"mezclar", Do::Mix}, {"masterizar", Do::Master}, {"masterear", Do::Master},
    {"arreglar", Do::Fix}, {"mejorar", Do::Fix}, {"reparar", Do::Fix}, {"corregir", Do::Fix, "corrig corrij"}, {"pulir", Do::Fix}, {"procesar", Do::Fix}, {"optimizar", Do::Fix}, {"solucionar", Do::Fix}, {"retocar", Do::Fix},
    {"limpiar", Do::Clean}, {"restaurar", Do::Clean}, {"depurar", Do::Clean},
    {"escuchar", Do::Hear}, {"oir", Do::Hear, "oig oy", "oye oyen oido oia"}, {"notar", Do::Hear}, {"percibir", Do::Hear}, {"sentir", Do::Hear, "sient"}, {"distinguir", Do::Hear, "disting"}, {"apreciar", Do::Hear},
    {"analizar", Do::Check}, {"revisar", Do::Check}, {"mirar", Do::Check}, {"medir", Do::Check, "mid"}, {"comprobar", Do::Check, "comprueb"}, {"examinar", Do::Check}, {"estudiar", Do::Check}, {"chequear", Do::Check}, {"checar", Do::Check}, {"valorar", Do::Check}, {"evaluar", Do::Check},
    {"decir", Do::Tell, "dig dic dij dir", "di dicho"}, {"averiguar", Do::Tell}, {"adivinar", Do::Tell}, {"descubrir", Do::Tell}, {"opinar", Do::Tell}, {"contar", Do::Tell, "cuent"}, {"explicar", Do::Tell}, {"aconsejar", Do::Tell}, {"recomendar", Do::Tell, "recomiend"}, {"sugerir", Do::Tell, "sugier"},
    {"exportar", Do::Export}, {"descargar", Do::Export}, {"renderizar", Do::Export}, {"bouncear", Do::Export}, {"guardar", Do::Save}, {"salvar", Do::Save},
    {"publicar", Do::Publish}, {"colgar", Do::Publish, "cuelg"}, {"lanzar", Do::Publish}, {"distribuir", Do::Publish, "distribuy"}, {"enviar", Do::Share}, {"mandar", Do::Share}, {"compartir", Do::Share}, {"pasar", Do::Share},
    {"ir", Do::Go, "", "ve vete vaya vayas vayan vayamos ir"}, {"llevar", Do::Go}, {"saltar", Do::Go}, {"avanzar", Do::Go}, {"adelantar", Do::Go}, {"retroceder", Do::Go}, {"volver", Do::Back, "vuelv"}, {"regresar", Do::Back},
    {"reproducir", Do::Play, "reproduzc"}, {"tocar", Do::Play, "", "play"}, {"parar", Do::Stop, "", "stop"}, {"detener", Do::Stop, "deteng detien", "deten"}, {"pausar", Do::Stop}, {"grabar", Do::Record}, {"regrabar", Do::Record},
    {"repetir", Do::Repeat, "repit"}, {"loopear", Do::Repeat}, {"duplicar", Do::Duplicate}, {"copiar", Do::Duplicate}, {"clonar", Do::Duplicate}, {"doblar", Do::Double},
    {"marcar", Do::Mark}, {"senalar", Do::Mark}, {"etiquetar", Do::Mark}, {"detectar", Do::Mark}, {"identificar", Do::Mark}, {"nombrar", Do::Name}, {"llamar", Do::Name}, {"renombrar", Do::Name}, {"bautizar", Do::Name}, {"titular", Do::Name},
    {"cuadrar", Do::Align}, {"alinear", Do::Align}, {"sincronizar", Do::Align}, {"encajar", Do::Align}, {"acompasar", Do::Align}, {"calzar", Do::Align}, {"ajustar", Do::Align}, {"caer", Do::Align, "caig"}, {"cuantizar", Do::Quantize},
    {"afinar", Do::Tune}, {"entonar", Do::Tune}, {"desafinar", Do::Detune}, {"desentonar", Do::Detune}, {"comparar", Do::Compare},
    {"deshacer", Do::Undo, "deshag deshic", "deshaz deshecho"}, {"anular", Do::Undo}, {"revertir", Do::Undo, "reviert"}, {"rehacer", Do::Redo, "rehag", "rehaz"},
    {"separar", Do::Split}, {"aislar", Do::Split}, {"abrir", Do::Open, "", "abierto abierta abiertos abiertas"}, {"ensenar", Do::Open}, {"mostrar", Do::Open, "muestr"}, {"cerrar", Do::Close, "cierr"}, {"conectar", Do::Open}, {"ver", Do::See, "", "ver veo ves vea veas viendo visto"},
    {"comprimir", Do::Compress}, {"apretar", Do::Compress, "apriet"}, {"ecualizar", Do::Equalize}, {"saturar", Do::Saturate}, {"distorsionar", Do::Saturate}, {"clipear", Do::Saturate}, {"petardear", Do::Saturate}, {"tronar", Do::Saturate, "truen"},
    {"panear", Do::Move}, {"mover", Do::Move, "muev"}, {"desplazar", Do::Move}, {"retrasar", Do::Move}, {"atrasar", Do::Move}, {"centrar", Do::Center}, {"ensanchar", Do::Widen}, {"ampliar", Do::Widen},
    {"igualar", Do::Level}, {"nivelar", Do::Level}, {"equilibrar", Do::Level}, {"estabilizar", Do::Level}, {"balancear", Do::Level}, {"emparejar", Do::Level},
    {"cortar", Do::Cut}, {"recortar", Do::Cut}, {"trocear", Do::Slice}, {"dividir", Do::Slice}, {"partir", Do::Slice}, {"picar", Do::Slice}, {"chopear", Do::Slice},
    {"preparar", Do::Ready}, {"dejar", Do::Leave}, {"mantener", Do::Leave, "manteng mantien"}, {"cambiar", Do::Change}, {"sustituir", Do::Change, "sustituy"}, {"reemplazar", Do::Change}, {"modificar", Do::Change}, {"variar", Do::Change},
    {"convertir", Do::Convert, "conviert"}, {"transformar", Do::Convert}, {"probar", Do::Try, "prueb"}, {"intentar", Do::Try}, {"transponer", Do::Transpose, "transpong", "transpon"}, {"transportar", Do::Transpose},
    {"importar", Do::Import}, {"cargar", Do::Import}, {"traer", Do::Import, "traig"}, {"acabar", Do::Finish}, {"terminar", Do::Finish}, {"rematar", Do::Finish}, {"completar", Do::Finish}, {"finalizar", Do::Finish},
    {"desvanecer", Do::Fade, "desvanezc"}, {"difuminar", Do::Fade}, {"pegar", Do::Hit}, {"golpear", Do::Hit}, {"reventar", Do::Hit, "revient"}, {"explotar", Do::Hit}, {"petar", Do::Hit}, {"romper", Do::Hit}, {"partirla", Do::Hit}, {"retumbar", Do::Boom}, {"temblar", Do::Boom, "tiembl"},
    {"pisar", Do::Clash}, {"chocar", Do::Clash}, {"pelear", Do::Clash}, {"estorbar", Do::Clash}, {"tapar", Do::Mask}, {"comer", Do::Mask}, {"tragar", Do::Mask}, {"opacar", Do::Mask}, {"matar", Do::Mask}, {"ahogar", Do::Mask}, {"aplastar", Do::Mask}, {"enterrar", Do::Mask, "entierr"}, {"opacar", Do::Mask}, {"cubrir", Do::Mask}, {"devorar", Do::Mask},
    {"molestar", Do::Annoy}, {"lastimar", Do::Harsh}, {"doler", Do::Harsh, "duel"}, {"cansar", Do::Annoy}, {"pinchar", Do::Harsh}, {"chirriar", Do::Harsh}, {"chillar", Do::Harsh}, {"raspar", Do::Harsh}, {"rasgar", Do::Harsh}, {"silbar", Do::Harsh},
    {"entender", Do::Clear, "entiend"}, {"faltar", Do::Lack}, {"sobrar", Do::Extra}, {"empezar", Do::Begin, "empiez"}, {"comenzar", Do::Begin, "comienz"}, {"arrancar", Do::Begin}, {"iniciar", Do::Begin}, {"entrar", Do::Begin},
    {"gustar", Do::Like}, {"convencer", Do::Like, "convenz"}, {"molar", Do::Like}, {"encantar", Do::Like}, {"flipar", Do::Like}, {"brillar", Do::Shine}, {"respirar", Do::Breathe},
    {"cantar", Do::Sing}, {"rapear", Do::Sing}, {"sonar", Do::Sound, "suen"}, {"seleccionar", Do::Select}, {"elegir", Do::Select, "elig elij"}, {"escoger", Do::Select, "escoj"},
    {"estirar", Do::Stretch}, {"acelerar", Do::Faster}, {"ralentizar", Do::Slower}, {"frenar", Do::Slower}, {"alargar", Do::Lengthen}, {"extender", Do::Lengthen, "extiend"}, {"prolongar", Do::Lengthen}, {"acortar", Do::Shorten}, {"encoger", Do::Shorten, "encoj"},
    {"invertir", Do::Reverse, "inviert"}, {"voltear", Do::Reverse}, {"girar", Do::Reverse}, {"entrenar", Do::Train}, {"unir", Do::Join}, {"juntar", Do::Join}, {"fusionar", Do::Join}, {"consolidar", Do::Join},
    {"buscar", Do::Search}, {"encontrar", Do::Search, "encuentr"}, {"comprar", Do::Search}, {"ayudar", Do::Help}, {"poder", Do::Can, "pued pud podr"}, {"saber", Do::Can, "sep sup sabr", "sabes sabe"}, {"deber", Do::Can},
    {"creer", Do::Other}, {"pensar", Do::Other, "piens"}, {"coger", Do::Other, "coj"}, {"tomar", Do::Other}, {"seguir", Do::Other, "sigu sig"}, {"funcionar", Do::Other}, {"servir", Do::Other, "sirv"}, {"durar", Do::Other}, {"llegar", Do::Other}, {"parecer", Do::Other, "parezc"}, {"quedar", Do::Other},
    {"salir", Do::Other, "salg saldr"}, {"tener", Do::Other, "teng tien tuv tendr"}, {"perder", Do::Other, "pierd"}, {"equivocar", Do::Other}, {"hablar", Do::Other}, {"trabajar", Do::Other}, {"jugar", Do::Other, "jueg"}, {"conseguir", Do::Other, "consig"}, {"tragar", Do::Other}, {"venir", Do::Other, "veng vien"}, {"esperar", Do::Other}, {"cuidar", Do::Other}, {"apartar", Do::Other}, {"ocupar", Do::Other}, {"pagar", Do::Other}, {"cobrar", Do::Other}, {"costar", Do::Other, "cuest"}, {"vender", Do::Other}, {"dormir", Do::Other, "duerm"}, {"bailar", Do::Other}, {"vivir", Do::Other}, {"morir", Do::Other, "muer"}, {"llorar", Do::Other}, {"olvidar", Do::Other}, {"cancelar", Do::Other}, {"acordar", Do::Other, "acuerd"}, {"recordar", Do::Other, "recuerd"}, {"agarrar", Do::Other}, {"pillar", Do::Other}, {"captar", Do::Other}, {"dedicar", Do::Other}, {"ensayar", Do::Other}, {"practicar", Do::Other}, {"arrastrar", Do::Other},
    {"gritar", Do::Life}, {"susurrar", Do::Life}, {"ladrar", Do::Life}, {"rebotar", Do::Life}, {"colar", Do::Life, "cuel"}, {"aburrir", Do::Life}, {"llover", Do::Life, "lluev"}, {"nevar", Do::Life, "niev"}, {"aprender", Do::Life}, {"existir", Do::Life}, {"caber", Do::Life, "quep"}, {"resbalar", Do::Life}, {"deslizar", Do::Life},
    {"cenar", Do::Life}, {"beber", Do::Life}, {"cocinar", Do::Life}, {"viajar", Do::Life}, {"conducir", Do::Life, "conduzc"}, {"manejar", Do::Life}, {"besar", Do::Life}, {"abrazar", Do::Life}, {"odiar", Do::Life}, {"caminar", Do::Life}, {"crecer", Do::Life, "crezc"}, {"nacer", Do::Life, "nazc"}, {"sufrir", Do::Life}, {"ganar", Do::Life}, {"gastar", Do::Life}, {"prestar", Do::Life}, {"robar", Do::Life}, {"enamorar", Do::Life}, {"fumar", Do::Life},
    {"despertar", Do::Life, "despiert"}, {"acostar", Do::Life, "acuest"}, {"pintar", Do::Life}, {"dibujar", Do::Life}, {"leer", Do::Life}, {"traducir", Do::Life, "traduzc"}, {"calcular", Do::Life}, {"currar", Do::Life}, {"descansar", Do::Life}, {"regalar", Do::Life}, {"cumplir", Do::Life}, {"rezar", Do::Life}, {"enfadar", Do::Life}, {"enojar", Do::Life}, {"marear", Do::Life}, {"ocurrir", Do::Life}, {"suceder", Do::Life}, {"rimar", Do::Life},
};

// De qué habla una palabra que no es verbo.
enum class Kind : unsigned char {
    None,      // no se conoce
    Common,    // palabra corriente: dice algo, pero no es nada del programa
    Filler,    // se puede pasar por alto sin perder nada: "la", "porfa", "bro"
    Comma, Number, Time,
    Name,      // el nombre de una pista del proyecto
    Title,     // un nombre nuevo: lo que va detrás de "llamada"
    Track,     // voz, beat, bombo...
    All,       // la canción, la mezcla, todo
    Fx, NoFx,  // un efecto que hay, y uno que se pide a menudo y no hay
    AnyFx, Chain, Tone, Place, Section, Style, Platform, Compose, Format, Instrument, Loud, Quiet, Degree,
    Nice, Poor,// de gusto: "que suene profesional", "suena a maqueta"
    Plain      // palabra corriente que no va de música: "manta", "partido", "madrid". Se conoce para no tomarla por otra
};

// Palabras que nombran una cosa del programa y su valor.
//   Track: el grupo de pistas. Fx: la clave del efecto. Section: la parte. Style: el patrón de batería.
//   Tone: la cualidad y su signo. "brillo+" es tener más brillo ("brillante") y "brillo-", menos ("apagada"). Con '!' es un defecto: si la
//   voz "está apagada", se arregla al revés. Con '=' es un nombre ("graves"): el verbo dice si se pone o se quita.
struct Noun {
    Kind kind;
    const char* value;
    const char* words;
};
inline constexpr Noun kNouns[] = {
    {Kind::Track, "voz", "voz vocal vox cantante vocalista acapella vocecita vozarron"}, {Kind::Track, "voces", "voces vocales"}, {Kind::Track, "coros", "coro coros armonia armonias backing backings"},
    {Kind::Track, "adlibs", "adlib adlibs"}, {Kind::Track, "dobles", "doble dobles doblaje doblajes"}, {Kind::Track, "beat", "beat beats bit bits instrumental instrumentales base bases musica"},
    {Kind::Track, "bateria", "bateria baterias drums percusion percusiones tambores ritmo ritmos"}, {Kind::Track, "bajo", "bajo bajos bass 808 subbajo contrabajo tololoche"}, {Kind::Track, "bombo", "bombo bombos kick kicks"},
    {Kind::Track, "caja", "caja cajas snare snares tarola redoblante"}, {Kind::Track, "charles", "charles charle hihat hihats hat hats platillo platillos plato platos"}, {Kind::Track, "palmas", "palmas clap claps"},
    {Kind::Track, "piano", "piano pianos teclado teclados teclas"}, {Kind::Track, "guitarra", "guitarra guitarras guitarrita viola violas lira"}, {Kind::Track, "sinte", "sinte sintes sintetizador synth synths pad pads"},
    {Kind::Track, "cuerdas", "cuerdas violin violines strings"}, {Kind::Track, "vientos", "trompeta trompetas trombon metales vientos saxo saxofon"}, {Kind::Track, "flauta", "flauta flautas"}, {Kind::Track, "campanas", "campana campanas"}, {Kind::Track, "ambiente", "ambiente ambientes"},
    {Kind::All, "todo", "todo mezcla mix master general salida cancion canciones tema temas temita rola rolita conjunto pieza"},

    {Kind::Fx, "reverb", "reverb reverberacion rever reverbe"}, {Kind::Fx, "delay", "delay delays eco ecos retardo"}, {Kind::Fx, "compressor", "compresor compresion compresores compressor"}, {Kind::Fx, "eq", "eq ecualizador ecualizacion"},
    {Kind::Fx, "deesser", "deesser desesser eses sibilancia sibilancias"}, {Kind::Fx, "gate", "gate puerta"}, {Kind::Fx, "saturation", "saturacion distorsion saturador overdrive drive grano"}, {Kind::Fx, "limiter", "limitador limiter"},
    {Kind::Fx, "tune", "autotune afinador afinacion tune melodyne"}, {Kind::NoFx, "chorus", "chorus flanger phaser"}, {Kind::NoFx, "vocoder", "vocoder talkbox"},
    {Kind::AnyFx, "todos", "efecto efectos plugin plugins"}, {Kind::Chain, "cadena", "cadena cadenas"},

    {Kind::Tone, "brillo=", "brillo brillos aire claridad nitidez"}, {Kind::Tone, "brillo+", "brillante claro nitido"}, {Kind::Tone, "brillo-!", "apagado oscuro opaco sordo mate"},
    {Kind::Tone, "dureza+!", "chillon chillona estridente aspero hiriente afilado chirriante duro punzante rasposo ronco"}, {Kind::Tone, "dureza-", "suave dulce sedoso"},
    {Kind::Tone, "cuerpo=", "cuerpo calor calidez peso"}, {Kind::Tone, "cuerpo+", "calido gordo lleno carnoso grueso profundo hombre macho analogico vintage"}, {Kind::Tone, "cuerpo-!", "fino delgado flaco hueco aflautado nino digital frio"},
    {Kind::Tone, "graves=", "graves grave subgraves subgrave sub"}, {Kind::Tone, "graves+!", "retumbon retumbona"}, {Kind::Tone, "medios=", "medios"}, {Kind::Tone, "agudos=", "agudos agudo"}, {Kind::Tone, "presencia=", "presencia"},
    {Kind::Tone, "caja+!", "metalico metalizado enlatado nasal gangoso"}, {Kind::Tone, "caja=!", "lata cajon carton bote cubo tubo hojalata nariz"}, {Kind::Tone, "barro+!", "embarrado borroso turbio sucio"}, {Kind::Tone, "barro=!", "barro suciedad"},
    {Kind::Tone, "pegada=", "pegada punch contundencia chispa fuerza potencia energia cana candela fuego garra"}, {Kind::Tone, "pegada+", "contundente"}, {Kind::Tone, "vida=", "vida alegria"}, {Kind::Tone, "vida-!", "soso fome aburrido muerto insipido desabrido repetitivo monotono cansino"},
    {Kind::Tone, "telefono", "telefono telefonico megafono walkie radio"}, {Kind::Tone, "robot", "robot robotico robotizado"}, {Kind::Tone, "agua", "agua lavadora submarino"}, {Kind::Tone, "ardilla", "ardilla pitufo helio"}, {Kind::Tone, "demonio", "demonio monstruo"},
    {Kind::Tone, "seca", "seco"}, {Kind::Tone, "mojada", "mojado"},
    {Kind::Place, "grande", "iglesia catedral estadio concierto cueva pabellon teatro tunel"}, {Kind::Place, "chico", "habitacion cuarto sala bano"},

    {Kind::Section, "intro", "intro introduccion intros"}, {Kind::Section, "verso", "estrofa estrofas verso versos"}, {Kind::Section, "pre", "preestribillo precoro"}, {Kind::Section, "estribillo", "estribillo estribillos hook hooks gancho"},
    {Kind::Section, "puente", "puente bridge"}, {Kind::Section, "drop", "drop drops"}, {Kind::Section, "final", "outro"}, {Kind::Section, "partes", "parte partes seccion secciones estructura"},

    {Kind::Style, "reggaeton", "reggaeton regueton regeton reggeton reguetton dembow perreo urbano"}, {Kind::Style, "trap", "trap drill"}, {Kind::Style, "boombap", "boombap hiphop rap"}, {Kind::Style, "pop", "pop rnb soul balada"},
    {Kind::Style, "house", "house techno electronica dance edm"}, {Kind::Style, "rock", "rock"},
    {Kind::Platform, "streaming", "spotify espotifai spotifai espotify spoty espoti youtube yutub tidal streaming plataformas instagram tiktok soundcloud redes deezer amazon distrokid tunecore cdbaby ditto amuse onerpm"}, {Kind::Platform, "apple", "apple itunes"},
    {Kind::Platform, "podcast", "podcast locucion entrevista"}, {Kind::Platform, "loud", "coche carro club discoteca antro boliche disco fiesta festival bafles bocinas"},
    {Kind::Compose, "chords", "acorde acordes progresion"}, {Kind::Compose, "melody", "melodia melodias"},
    {Kind::Format, "mp3", "mp3"}, {Kind::Format, "wav", "wav wave"}, {Kind::Format, "flac", "flac"}, {Kind::Format, "midi", "midi"}, {Kind::Format, "zip", "zip"},

    {Kind::Nice, "", "profesional pro premium comercial bonito guapo guay chulo lujo brutal increible perfecto tremendo bestial exito exitos hit temazo caro redondo elegante pegadizo molon genial buenisimo rompedor famoso top chido chingon cabron perron padrisimo bacano bakan chevere chimba copado zarpado barbaro piola joya bestia hostia"},
    {Kind::Poor, "", "casero amateur maqueta demo cutre plano barato feo pobre vacio cargado amontonado barullo lio desordenado"},
    {Kind::Loud, "", "alto fuerte fortisimo potente presente adelante cerca pasado excesivo"}, {Kind::Quiet, "", "flojo debil lejos lejano atras perdido tapado enterrado escondido ahogado hundido sepultado"},
    {Kind::Degree, "", "muy demasiado demasiada demasiados demasiadas tan bastante super medio mas menos algo tanto tanta tantos tantas mucho mucha muchos muchas"},
};

// Se pueden pasar por alto: no cambian lo que se pide.
inline constexpr const char* kFiller =
    "a al ante con contra de del desde e el ella ellas ello ellos en entre es esta estan este esto estos estas ese esa eso esos esas estaba ha han hasta hay he hoy ahora ahorita ahi aca aqui alla alli la las le les lo los me mi mis mia mio mios mias "
    "nos nuestra nuestro o os para pero por porque pues que quien se ser si sino son soy su sus suyo te ti tu tus tuyo tuya u un una uno unos unas va van vas voy vamos y ya yo asi cosa cosas entonces luego despues primero ademas tambien aunque como "
    "poco poquito pelin pizca toque puntito tantito poquitin pellizco chin poca pocas pocos par bien bueno buena mejor siempre todavia aun todas todos toda "
    "porfa porfavor porfis porfi favor gracias hola buenas hey ey oye mira venga vale ok okey okay dale anda plis please uf uff ay ah eh jaja jajaja mmm verdad vez veces rato ratos momento momentos gente estoy estaria estaban esten estuviera sea sean fuera fue era eran haber hubiera tal tipo rollo plan onda digamos "
    "tenga tengan tiene tienen tengo tenia ni donde cuando cual cuales cuanto cuanta cuantos cuantas alguna algun alguno algunas algunos sobre hacia mientras segun justo justamente mero basicamente literal simplemente realmente practicamente automaticamente automatico automatica solito solita "
    "principal principales haya hayan podrias puedes puede podemos pudieras sera seria quedaria quedo queda quede parece creo digo opino idea ideas manera forma modo estar ser has hemos habia entero entera enteros enteras durante propia propio propias propios usted ustedes ";

// A quién se llama y cómo se saluda: delante de lo que se pide, se quita.
inline constexpr const char* kCalls =
    "tio tia bro hermano hermana jefe crack compa wey guey parce pana amigo amiga maestro maquina profe tronco nene loco papi mami rey klk che mano manito man brother broder compadre carnal cuate parcero parcera parceros pibe chaval chacho illo quillo quiyo boludo weon huevon causa mijo mija chamo chama "
    "tigre fiera campeon bb hermanito hermanita amiguito amiguita papito mamita cabron uy uyy uh oh ups wow uf uff ay ah eh jaja jajaja mmm oye mira venga vale ok okey okay hey ey porfa favor porfavor porfis porfi gracias hola buenas anda dale plis please";

// Palabras corrientes: no se corrigen y no son nada del programa. Con las de la instrumental y los nombres de los instrumentos, que se
// miran aparte, evitan que una palabra de verdad se "corrija" a otra.
inline constexpr const char* kCommon =
    "adios chao chau bye abajo arriba debajo encima detras delante frente izquierda derecha centro lado lados costados cerca fuera dentro afuera adentro medio principio inicio comienzo final fin mitad primera primer segunda segundo tercera tercer cuarta quinta octava ultima ultimo ultimas ultimos primeros primeras anterior siguiente nueva nuevo nuevas nuevos vieja viejo antigua antiguo "
    "antes hora dia noche semana manana tarde temprano pronto minuto minutos segundos compas compases tiempo tiempos rapido rapida rapidas rapidos lento lenta lentos lentas despacio deprisa largo larga largos largas corto corta cortos cortas ancho ancha estrecho grande grandes pequeno pequena gran chico chica chicos "
    "tempo bpm velocidad volumen nivel niveles fader ganancia db dbs decibelio decibelios decibel decibeles semitono semitonos tono tonos tonalidad escala clave nota notas sostenido bemol menor mayor frecuencia frecuencias hercios lufs pico picos frase frases golpe golpes transitorio transitorios ataque respiracion respiraciones respiro silencio silencios hueco huecos ruido ruidos zumbido hum hiss siseo estatica interferencia interferencias clics clic click chasquidos chasquido crujido crujidos "
    "pista pistas track tracks canal canales proyecto proyectos sesion plantilla archivo archivos audio audios clip clips trozo trozos region toma tomas grabacion grabaciones sonido sonidos instrumento instrumentos letra letras lirica verso linea lineas palabra palabras titulo nombre nombres version versiones revision copia copias cambios historial ventana pantalla boton menu opcion opciones ajustes configuracion mezclador inspector navegador "
    "luces tema color colores modo claro microfono micro auriculares cascos altavoz altavoces parlantes movil celular telefono ordenador computadora portatil tele television mono estereo latencia bufer tarjeta entrada salidas bus buses envio envios sidechain automatizacion loop bucle metronomo claqueta clic pausa mute muteado solo solos "
    "fade fundido fundidos corte parada fallo fallos error errores problema problemas falla detalle detalles duda pregunta respuesta opinion consejo consejos ayuda diferencia sentido enlace enlaces link links video videos pagina internet web correo whatsapp foto portada dinero precio gratis licencia derechos permiso autor "
    "mastering calidad despacito acaso arpegio arpegios tresillo tresillos corcheas negras blancas octavas tranquilo tranquila tranquilos tranquilas malo mala mal fatal horrible horroroso raro rara raros raras fino limpio limpia limpias limpios sencillo sencilla simple facil dificil normal natural artificial real falso "
    "triste tristes alegre alegres feliz epico epica romantico romantica agresivo agresiva misterioso oscuro moderno moderna clasico clasica actual latino latina espanol espanola callejero movido movida animado animada relajado relajada artista artistas rapero rapera productor ingeniero estudio radio "
    "listo lista listos listas preparado preparada terminada terminado acabada acabado completo completa mio cierto seguro segura distinto distinta distintas distintos diferente diferentes parecido parecida similar similares suelto suelta sueltas sueltos junto juntos juntas separado separada solo sola solas igualado "
    "spedup slowed remix acustica acustico milisegundo milisegundos ms ventilador aire acondicionado calle coches perro perros nevera pitido pitidos saliva garganta boca nariz oido oidos cabeza mano manos corazon amor mundo casa trabajo chiste comida gato mama papa novia novio hijo hija mujer hombres mujeres femenina femenino masculina masculino persona personas temporada verano invierno barrio "
    "listas ranking tendencia cosa rara demasiado cacho cachos pedazo pedazos fragmento extracto  plays reproducciones retraso retrasos ningun ninguna ninguno karaoke entrenamiento ia descargas ladrido ladridos claxon bocinazo soplido soplo audifonos frenazo tos estornudo eco bastantes varios varias doscientos trescientos cero uno dos tres cuatro cinco seis siete ocho nueve diez once doce trece catorce quince dieciseis diecisiete dieciocho diecinueve veinte treinta cuarenta cincuenta sesenta setenta ochenta noventa cien ciento coma punto "
    "break breaks filtro filtros vinilo vinilos colaboracion colabo descuadrado descuadrada descuadrados descuadradas desfasado desfasada desfasados destiempo atrasado atrasados atrasada adelantado adelantados adelantada desacompasado sincronizado cuadrado afinado afinada afinados desafinado gallo gallos falsa falsas falso referencia balance espacio profundidad anchura estereofonia repaso retoque pasada vuelta magia "
    "carino mierda filipino disco radio tele plata oro pasta fondo mitad cuarto tercio doble triple maximo minimo tope maxima minima posicion sitio lugar zona rejilla cuadricula regla marcador marcadores compilacion album single ep feat freestyle ensayo directo concierto "
    "no sin nada nunca tampoco solo apenas casi cada otra otro otras otros misma mismo mismos mismas igual excepto salvo posible demas resto ambos ambas menos mas peor horrores natural claramente facilmente directamente automaticamente automatico automatica automatizada manual manualmente internet app programa aplicacion surge";

// Palabras de todos los días que no van de música. Solo se conocen: así "manta" no se corrige a "manda" ni "partido" manda partir nada. Lo que se
// pide con ellas y no es de la canción se contesta como un chiste.
inline constexpr const char* kPlain =
    "abuela abuelo abuelas abuelos primo prima primos primas sobrino sobrina vecino vecina vecinos vecinas colega colegas cunado cunada suegra suegro esposa esposo marido bebe bebes muchacho muchacha muchachos muchachas piba pibes morro morra morros chavo chava chavala nena senor senora senores senoras dios virgen santo santa diablo "
    "angel angeles reina principe princesa profesor profesora doctor doctora medico policia policias ladron soldado bombero abogado camarero cocinero alcalde presidente ministro politico politicos politica gobierno elecciones cobija cobijas manta mantas sabana sabanas almohada cama camas silla sillas mesa mesas sofa llave llaves "
    "reloj gafas camisa camisas camiseta pantalon pantalones zapato zapatos zapatillas ropa vestido vestidos falda abrigo chaqueta gorra calcetines bolso mochila maleta bolsa papel papeles libro libros cuaderno lapiz boligrafo revista periodico carta cartas regalo regalos juguete juguetes pelota balon bicicleta bici moto motos "
    "autobus tren trenes avion aviones barco barcos taxi metro gasolina aceite leche pan queso jamon huevo huevos carne pollo pescado arroz patata patatas papas tortilla ensalada sopa pizza hamburguesa fruta manzana platano limon cerveza cervezas vino cafe ron whisky refresco desayuno almuerzo cena cenas merienda azucar sal pimienta "
    "receta recetas playa playas campo montana montanas bosque rio lago mar mares isla islas ciudad ciudades pueblo pueblos plaza parque parques hospital colegio escuela instituto universidad oficina tienda tiendas supermercado mercado banco bancos hotel hoteles restaurante restaurantes bar bares gimnasio aeropuerto estacion "
    "carretera autopista esquina cocina salon jardin garaje terraza balcon azotea patio pasillo escalera escaleras ascensor techo tejado suelo pared paredes piso pais paises estado cielo tierra luna estrella estrellas planeta nube nubes nieve tormenta trueno clima temperatura grados ano anos mes meses siglo siglos lunes martes "
    "miercoles jueves viernes sabado domingo enero febrero marzo abril mayo junio julio agosto septiembre octubre noviembre diciembre primavera otono ayer anteayer anoche mediodia medianoche madrugada madrugadas cumpleanos navidad vacaciones boda bodas entierro examen examenes deberes ojo ojos brazo brazos pierna piernas pie pies "
    "dedo dedos rodilla espalda estomago barriga pecho sangre hueso huesos piel dolor fiebre gripe resfriado medicina pastilla sueno suenos hambre sed miedo pena verguenza rabia risa llanto lagrima lagrimas beso besos abrazo abrazos muerte salud suerte mentira mentiras historia historias cuento cuentos novela novelas pelicula "
    "peliculas serie series capitulo noticia noticias juegos partido partidos equipo equipos gol goles liga copa mundial futbol baloncesto tenis deporte deportes entrenador jugador jugadores arbitro carrera carreras premio premios concurso loteria apuesta apuestas euros pesos dolares deuda deudas factura facturas impuesto impuestos "
    "alquiler sueldo contrato contratos empresa empresas negocio negocios cliente clientes trabajito curro laburo chamba lana billete billetes millon millones ricos ricas joven jovenes rubia rubio morena moreno calvo tonto tonta tontos inteligente loca locos locas borracho borracha cansado cansada enfermo enferma sano sana contento "
    "contenta enfadado enojado enamorada soltero soltera casado casada libre libres ocupado ocupada cerrado cerrada caliente calientes tibio fresco fresca congelado gris amarillo amarilla rojo roja rojos rojas azul azules verde verdes blanco blanca blancos negro negra negros morado morada peligroso peligrosa importante importantes "
    "imposible probable extrano extrana curioso curiosa gracioso graciosa interesante serio amable educado grosero valiente cobarde honesto perezoso inutil especial especiales quiza quizas talvez jamas totalmente completamente absolutamente exactamente especialmente normalmente generalmente finalmente rapidamente lentamente "
    "tranquilamente seguramente posiblemente probablemente afortunadamente desgraciadamente ultimamente recientemente fotos imagen imagenes dibujo dibujos cuadro cuadros arte artes medida medidas numero numeros cantidad metros kilometro kilometros kilo kilos litro litros porciento facebook twitter twitch telegram google chat mensaje "
    "mensajes grupo grupos llamada llamadas seguidores visitas likes comentario comentarios perfil cuentas contrasena usuario password story stories correos puta puto putas putos cono joder jodido jodida carajo pinche pendejo gilipollas cabrones culo hostias tacos palabrota palabrotas groseria groserias insulto insultos taco tiradera "
    "previa parranda farra pachanga vueltas pelo pelos cola colas corriente corrientes ingles frances italiano portugues aleman japones chino coreano idioma idiomas maria jose juan luis carlos ana laura pedro pablo jorge miguel david daniel alejandro alex jonathan jonatan mateo lucas hugo martin sofia lucia paula marta elena carmen "
    "javier sergio adrian ivan raul fernando francisco antonio manuel alberto roberto ricardo eduardo diego andres sebastian santiago nicolas camila valentina isabella mariana gabriela andrea natalia claudia patricia veronica silvia cristina isabel teresa rosario rocio nuria irene sandra monica raquel susana beatriz angela madrid "
    "barcelona valencia sevilla malaga bilbao zaragoza ibiza mexico bogota medellin cali lima quito caracas panama miami londres paris roma berlin tokio argentina chile colombia peru venezuela ecuador bolivia uruguay paraguay cuba honduras guatemala espana europa america africa asia barca betis atletico messi cristiano mitades sitios "
    "lugares maleantes malandro malandros malandra ventiladores elefante leon lobo caballo vaca cerdo raton pajaro pajaros mosca moscas arana serpiente tiburon pez peces zoo mascota mascotas motor motores maquinas obra obras martillo taladro lluvioso nublado hamaca pesadilla pesadillas guerra paz fe esperanza destino futuro recuerdo "
    "recuerdos secreto secretos promesa promesas sorpresa sorpresas tarea tareas objetivo objetivos razon razones motivo motivos ejemplo ejemplos resultado resultados fracaso oportunidad ley leyes puntos";

// Lo que el dictado parte, junta o escribe de otra manera.
struct Swap {
    const char *heard, *meant;
};
inline constexpr Swap kDictation[] = {
    {"esq", "es que"}, {"esque", "es que"}, {"eme pe tres", "mp3"}, {"eme pe 3", "mp3"}, {"eme pe3", "mp3"}, {"emepe3", "mp3"}, {"emepe 3", "mp3"}, {"emepetres", "mp3"}, {"m p 3", "mp3"}, {"mp 3", "mp3"}, {"uav", "wav"}, {"guav", "wav"}, {"guab", "wav"}, {"uab", "wav"}, {"wab", "wav"},
    {"auto tune", "autotune"}, {"auto tun", "autotune"}, {"auto-tune", "autotune"}, {"oto tune", "autotune"}, {"rever", "reverb"}, {"reverbe", "reverb"}, {"yutub", "youtube"}, {"espotifai", "spotify"}, {"spotifai", "spotify"}, {"espoti", "spotify"}, {"autotun", "autotune"}, {"autotiun", "autotune"}, {"de esser", "deesser"}, {"de-esser", "deesser"}, {"noise gate", "gate"}, {"puerta de ruido", "gate"},
    {"boom bap", "boombap"}, {"bum bap", "boombap"}, {"bun bap", "boombap"}, {"boom-bap", "boombap"}, {"hip hop", "hiphop"}, {"dem bow", "dembow"}, {"r&b", "rnb"}, {"r and b", "rnb"}, {"r b", "rnb"}, {"es potify", "spotify"}, {"you tube", "youtube"}, {"apple music", "apple"}, {"tik tok", "tiktok"},
    {"side chain", "sidechain"}, {"hi hat", "hihat"}, {"hi-hat", "hihat"}, {"hi hats", "hihats"}, {"ad libs", "adlibs"}, {"ad lib", "adlib"}, {"ad-libs", "adlibs"}, {"pre estribillo", "preestribillo"}, {"pre-estribillo", "preestribillo"}, {"pre coro", "precoro"}, {"voice lab", "voicelab"}, {"speed up", "spedup"}, {"sped up", "spedup"}, {"speed-up", "spedup"}, {"nightcore", "spedup"}, {"slow and reverb", "slowed reverb"}, {"slowed and reverb", "slowed reverb"}, {"piano roll", "pianoroll"},
    {"ala", "a la"}, {"alos", "a los"}, {"alas", "a las"}, {"ami", "a mi"}, {"aver", "a ver"}, {"ase falta", "hace falta"}, {"de ve", "db"}, {"de be", "db"}, {"q", "que"}, {"k", "que"}, {"xq", "porque"}, {"pq", "porque"}, {"x", "por"}, {"pa", "para"}, {"pal", "para el"}, {"tb", "tambien"}, {"tmb", "tambien"}, {"d", "de"}, {"ta", "esta"}, {"bn", "bien"},
    {"vo", "voz"}, {"bo", "voz"}, {"to", "todo"}, {"toa", "toda"}, {"un par de", "2"}, {"mazo de", "mucho"}, {"mogollon de", "mucho"}, {"mazo", "muy"}, {"medio db", "0.5 db"}, {"medio decibelio", "0.5 db"}, {"fade out", "fundido final"}, {"fadeout", "fundido final"}, {"fade in", "fundido principio"}, {"fundido de salida", "fundido final"}, {"fundido de entrada", "fundido principio"},
    {"por favor", "porfa"}, {"a ver", "ey"}, {"en plan", "ey"}, {"o sea", "ey"}, {"si o si", "ey"}, {"segunda voz", "armonia"}, {"segundas voces", "armonias"}, {"voces de fondo", "coros"}, {"ocho cero ocho", "808"}, {"ochocientos ocho", "808"},
    // Hacia dónde, y "nada más" cuando quiere decir "solo"
    {"patras", "para atras"}, {"pa tras", "para atras"}, {"hasta atras", "para atras"}, {"pa lante", "para adelante"}, {"palante", "para adelante"}, {"pa alante", "para adelante"}, {"para alante", "para adelante"}, {"para lante", "para adelante"}, {"para delante", "para adelante"}, {"pa delante", "para adelante"}, {"alante", "adelante"}, {"lante", "adelante"}, {"pabajo", "para abajo"}, {"parriba", "para arriba"}, {"pafuera", "fuera"}, {"pa fuera", "fuera"},
    {"nomas", "solo"}, {"nada mas que", "solo"}, {"na mas que", "solo"}, {"nada mas", "solo"}, {"na mas", "solo"}, {"namas", "solo"}, {"unicamente", "solo"}, {"solamente", "solo"}, {"mas o menos", "ey"}, {"por lo menos", "ey"}, {"al menos", "ey"}, {"mas bien", "ey"},
    // Efectos e instrumentos como suenan
    {"gitarra", "guitarra"}, {"gitara", "guitarra"}, {"guitara", "guitarra"}, {"quitarra", "guitarra"}, {"di ley", "delay"}, {"dilei", "delay"}, {"diley", "delay"}, {"dilay", "delay"}, {"di lay", "delay"}, {"de lay", "delay"}, {"deley", "delay"}, {"corus", "chorus"}, {"korus", "chorus"}, {"reve", "reverb"}, {"al reve", "al reves"}, {"tape stop", "frenazo"}, {"t pain", "tpain"},
    {"jai jats", "hihats"}, {"jai jat", "hihats"}, {"jay jats", "hihats"}, {"hay jats", "hihats"}, {"hay hats", "hihats"}, {"hai hats", "hihats"}, {"hai hat", "hihats"}, {"ji jats", "hihats"}, {"jaijats", "hihats"}, {"jihats", "hihats"}, {"high hats", "hihats"}, {"high hat", "hihats"}, {"plei", "play"}, {"pley", "play"},
    // Deprisa y desde el móvil
    {"a hora", "ahora"}, {"haber si", "ey"}, {"quel", "que el"}, {"qel", "que el"}, {"qla", "que la"}, {"aque", "a que"}, {"enel", "en el"}, {"dela", "de la"}, {"pala", "para la"}, {"dspues", "despues"}, {"dsps", "despues"}, {"dps", "despues"}, {"tmbn", "tambien"}, {"tbn", "tambien"}, {"xfa", "porfa"}, {"nose", "no se"}, {"na", "nada"}, {"toy", "estoy"}, {"wasap", "whatsapp"}, {"guasap", "whatsapp"}, {"wassap", "whatsapp"}, {"wsp", "whatsapp"}, {"cel", "movil"}, {"celu", "movil"}, {"compu", "ordenador"}, {"k lo k", "klk"}, {"q lo q", "klk"}, {"que onda", "que tal"}, {"q onda", "que tal"},
    // Cuánto
    {"casi que", "casi"}, {"poquitito", "poquito"}, {"poquitico", "poquito"}, {"poquitillo", "poquito"}, {"tantitito", "poquito"}, {"niquelada", "brutal"}, {"niquelado", "brutal"}, {"de puta madre", "brutal"}, {"de la hostia", "brutal"}, {"la hostia", "brutal"}, {"de la verga", "brutal"}, {"de lujo", "brutal"}, {"arta", "mucha"}, {"harta", "mucha"}, {"arto", "mucho"}, {"harto", "mucho"}, {"un monton de", "mucho"}, {"un monton", "mucho"}, {"un huevo", "mucho"}, {"una barbaridad", "mucho"}, {"que te cagas", "mucho"}, {"que flipas", "mucho"}, {"rayita", "db"}, {"rayitas", "db"}, {"rayas", "db"}, {"puntito mas", "poquito mas"},
    // De un lado a otro
    {"de un oido a otro", "de lado a lado"}, {"de un oido al otro", "de lado a lado"}, {"de una oreja a otra", "de lado a lado"}, {"de un lado a otro", "de lado a lado"}, {"de un lado al otro", "de lado a lado"}, {"de izquierda a derecha", "de lado a lado"}, {"de derecha a izquierda", "de lado a lado"},
};

// Lo que se dice de una instrumental y quien las hace no conoce, dicho con palabras que sí. 'missing': un estilo que todavía no hay; se avisa.
struct BeatWord {
    const char *heard, *meant;
    const char* missing = "";
};
inline constexpr BeatWord kBeatWords[] = {
    {"igual que este", "otra parecida"}, {"igual que esta", "otra parecida"}, {"igual a este", "otra parecida"}, {"igual a esta", "otra parecida"}, {"parecido a este", "otra parecida"}, {"parecida a esta", "otra parecida"},
    {"mas groove", "mas ritmo"}, {"mas swing", "mas ritmo"}, {"mas cadencia", "mas ritmo"}, {"mas perreo", "mas ritmo y con energia"}, {"mas sabor", "mas ritmo y con energia"}, {"mas flow", "mas ritmo y con energia"}, {"mas color", "mas movimiento y con energia"}, {"mas vida", "mas movimiento y con energia"}, {"mas alegria", "mas alegre"}, {"de playa", "de verano"}, {"playa", "verano"}, {"playera", "veraniega"}, {"previa", "fiesta"}, {"parranda", "fiesta"}, {"farra", "fiesta"}, {"enamorados", "romantica"},
    {"rkt", "reggaeton de fiesta", "RKT"}, {"turreo", "reggaeton de fiesta", "turreo"}, {"champeta", "afrobeat de fiesta", "champeta"}, {"guaracha", "house de fiesta", "guaracha"}, {"aleteo", "house de fiesta", "aleteo"}, {"vallenato", "balada con acordeon", "vallenato"},
};

}  // namespace surge::lang

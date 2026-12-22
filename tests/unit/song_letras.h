#pragma once
// Letras originales de RICJURAM STUDIOS para probar services/song: una por género, con y sin partes marcadas.
#include <vector>

namespace songtest {

struct Letra {
    const char *key, *style;
    double low, mid, high;   // registro de la voz con la que se prueba (Hz)
    const char* text;
};

inline const std::vector<Letra>& letras() {
    static const std::vector<Letra> k = {
        {"trap", "trap triste con piano a 140", 82, 116, 185, R"(Cuarto sin luz

[Verso 1]
Otra madrugada mirando el techo
Guardo tus promesas debajo del pecho
Dejaste en visto lo que te había escrito
Y este cuarto sin luz se volvió infinito
La lluvia golpea la misma ventana
Donde me juraste volver por la mañana (mentira)
Cuento los billetes, no cuento contigo
Me sobra la plata, me falta el abrigo

[Pre-coro]
Dime qué hago con todo este frío
Si tu lado de la cama está vacío

[Coro]
Te llamo y no estás
Me hundo un poco más
Las luces se apagan y sigo despierto
Hablando contigo como si fuera cierto
Te llamo y no estás
Y no puedo más

[Verso 2]
Cambié de ciudad y cambié de amigos
Pero tu fantasma se vino conmigo
Me compré un reloj que no marca tu hora
Y aun así te busco cuando llega la aurora (ey)

[Pre-coro]

[Coro]
)"},
        {"reggaeton", "reggaetón romántico", 165, 233, 392, R"([Intro]
(Ey, ven)

[Verso 1]
Entraste a la pista y se paró el reloj
Con ese vestido encendiste el salón
Te miro de lejos, me acerco despacio
Entre tanta gente nos sobra el espacio

[Pre-coro]
Y si me preguntas a dónde nos vamos
Yo solo te digo que nos quedamos

[Coro]
Báilame pegado hasta que salga el sol
Que la luna sabe lo que somos los dos
Báilame pegado, no me digas adiós
Que esta noche es tuya y la canción es de los dos

[Verso 2]
Tu risa me gana cualquier discusión
Tu boca es la calle de mi perdición
No quiero promesas, no quiero un anillo
Me basta contigo y un ritmo sencillo

[Pre-coro]

[Coro]

[Puente]
Bajito, bajito
Me hablas al oído
Bajito, bajito
Y pierdo el sentido

[Coro]
)"},
        {"dembow", "dembow de fiesta", 98, 139, 233, R"([Coro]
Se prendió el barrio, se prendió
Sube la bocina que la noche empezó
Se prendió el barrio, se prendió
Y el que no baila es porque no llegó

[Verso 1]
La doña en la esquina moviendo la cintura
El primo en el carro con tremenda locura
Retumba la calle, retumba la acera
Que venga la gente, que venga cualquiera
Yo vengo de abajo con flow y con calma
Traigo la candela metida en el alma
Si apagan la música yo canto a capela
Que aquí no se duerme ni la abuela

[Coro]

[Verso 2]
Dale, que se rompa la suela del zapato
Que aquí nos quedamos un rato y otro rato
Con hielo en el vaso, sin hielo en la mirada
Nos vamos mañana, si acaso, de madrugada

[Coro]
)"},
        {"drill", "drill oscuro", 87, 123, 196, R"([Verso 1]
Bajo la capucha no ves mi mirada
Camino de noche, no espero de nada
Crecí con el ruido de aquella sirena
Mi madre rezando, tragando la pena
Hablaron de más y se quedaron cortos
Yo sigo en silencio, por eso les importo
Tengo dos hermanos que ya no regresan
Los llevo en el pecho, por eso me pesa

[Coro]
No mires atrás
Que la calle no da paz
No mires atrás
Lo que se va se va

[Verso 2]
Aprendí de números contando monedas
Aprendí de amigos el día que te quedas
Solo en la esquina con frío y con hambre
Y no te contesta ni quien lleva tu sangre

[Coro]
)"},
        {"boombap", "boom bap rapeado con piano", 90, 125, 200, R"([Verso 1]
Saqué del cajón mi cuaderno de rimas
Con manchas de café y las esquinas vencidas
Ahí estaba el chico que fui con quince años
Contando por versos el precio del daño
Mi abuelo decía que el tiempo es un río
Que el agua que pasa no vuelve a su sitio
Yo puse en un ritmo su voz de tabaco
Y ahora me escucha hasta el último saco

[Coro]
Vuelvo a mi cuaderno viejo
Donde nadie me mintió
Cada página un espejo
De lo que el tiempo borró

[Verso 2]
No vendo mi historia por cuatro aplausos
Prefiero diez manos que cien mil abrazos falsos
La fama es un taxi con el contador roto
Te lleva muy lejos, te cobra por foto

[Coro]
)"},
        {"rnb", "r&b romántico y suave", 147, 208, 349, R"([Verso 1]
Se queda tu perfume en mi camisa
Y en el espejo queda tu sonrisa
Las horas se nos caen de la mano
Como se cae la tarde en el verano

[Pre-coro]
No tengas prisa
Que todo el tiempo es nuestro

[Coro]
Quédate un poquito más
Que la noche no se acaba
Quédate un poquito más
Que me gusta tu mirada

[Verso 2]
Dibujo tu nombre en la ventana
Y lo borra el sol cada mañana
Si el mundo se nos cae en un segundo
Que me encuentre dentro de tu mundo

[Pre-coro]

[Coro]
)"},
        {"corrido", "corrido alegre con requinto", 110, 156, 262, R"([Verso 1]
Nació en un rancho perdido
Donde el camino se acaba
Con un sombrero prestado
Y una guitarra gastada
Su padre le dio un consejo
La tarde que se marchaba
El que trabaja no pierde
Aunque no gane en la jugada

[Coro]
Y vuela, vuela, paloma
Dile a mi tierra querida
Que el hijo que se fue pobre
No se ha olvidado en la vida

[Verso 2]
Cruzó montañas y ríos
Durmió debajo de un puente
Hoy tiene casa y caballos
Y el corazón de su gente

[Coro]
)"},
        {"pop", "pop alegre", 175, 247, 415, R"([Verso 1]
Hoy me levanté con ganas de correr
De abrir la ventana y echarme a volar
Dejé las tristezas debajo del café
Y salí a la calle a verte pasar

[Pre-coro]
Y no me importa si llueve o si hace sol
Hoy todo me suena a la misma canción

[Coro]
Domingo de sol
La vida contigo sabe mejor
Domingo de sol
Y bailan los coches a nuestro alrededor

[Verso 2]
Tú llevas zapatos de cada color
Yo llevo tres días sin saber qué hora es
Si el lunes nos busca, que espere un poco
Que estamos ocupados del revés

[Pre-coro]

[Coro]

[Puente]
Y si mañana se nubla otra vez
Pintamos el cielo del color que es

[Coro]
)"},
        {"balada", "balada triste con piano", 98, 139, 233, R"([Verso 1]
Guardé las cartas que no te mandé
En una caja que nunca se abrió
Hablan de todo lo que no te conté
Y del invierno que a mí me quedó

[Verso 2]
Paso las tardes contando el reloj
Buscando un sitio donde no estés tú
Pero en la casa resuena tu voz
Cada vez que se apaga la luz

[Coro]
Vuelve, aunque sea a decirme adiós
Que me dejaste la herida sin dos
Vuelve, que el tiempo no quiso curar
Lo que tus manos supieron quemar

[Puente]
Y si algún día preguntas por mí
Diles que sigo esperándote aquí

[Coro]
)"},
        {"afrobeat", "afrobeat alegre", 156, 220, 370, R"([Verso 1]
La brisa del puerto me trajo tu voz
Venías cantando descalza hacia el sol
Con sal en los labios y arena en los pies
Me dijiste hola y me quedé otra vez

[Coro]
Mueve la marea
Mueve el corazón
Todo lo que suena
Suena por los dos

[Verso 2]
No traje maletas, no traje reloj
Me traje las ganas de verte y ya estoy
Que toque la banda, que cante el tambor
Que nadie se duerma sin ver el color

[Coro]
)"},
        {"house", "house elegante", 165, 233, 392, R"([Verso 1]
Las luces dibujan tu sombra en mí
Se borra la calle, se queda aquí
No digas palabras, déjalas ir
Que el cuerpo recuerda cómo vivir

[Coro]
Levántame, levántame
Que esta noche no quiero caer
Levántame, levántame
Hasta ver el amanecer

[Verso 2]
La puerta se cierra detrás de los dos
El ritmo nos lleva, no manda el reloj

[Coro]
)"},
        {"lofi", "lo-fi tranquilo", 104, 147, 247, R"(Llueve despacio sobre el balcón
Se enfría el té y se apaga la voz
Tengo un cuaderno y ganas de nada
Y una canción que se quedó a medias

Déjame aquí, con mi lluvia y mi calma
Déjame aquí, que me cura el alma

Pasan los trenes, no llevo billete
El gato duerme sobre mi suerte
No tengo prisa por ser alguien más
Hoy solo quiero mirar y mirar

Déjame aquí, con mi lluvia y mi calma
Déjame aquí, que me cura el alma
)"},
        {"perreo", "perreo sucio", 92, 131, 220, R"([Coro]
Dale, mami, dale hasta abajo
Que la noche paga el trabajo
Dale, mami, dale hasta abajo
Que mañana ya no trabajo

[Verso 1]
Llegó con las botas y puso su ley
Le piden permiso, la tratan de rey
No busca marido, no busca problema
Se compra lo suyo y se escribe el poema
El humo la envuelve, la barra la llama
Se ríe de todos, no debe ni a su cama
Tiene en la mirada la luz de un incendio
Y todo el que mira se queda en silencio

[Coro]
)"},
    };
    return k;
}

}  // namespace songtest

// De un trozo de la letra a las palabras que se cantan: cifras, siglas, risas, abreviaturas de mensaje, palabras inglesas
// de uso corriente y, si no hay otra, una lectura aproximada de la que se avisa.
#include <algorithm>
#include <map>
#include <set>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {

// Palabras que no se leen con las reglas del español: "sí-la-bas | sonidos". El apóstrofo marca la sílaba acentuada; una
// palabra sin él no lleva acento.
struct Entry {
    const char *word, *text, *phones;
    bool spanishToo;   // también se escribe así una palabra española: solo si la de al lado es inglesa
};

const std::vector<Entry>& entries() {
    static const std::vector<Entry> k = {
        // Interjecciones y muletillas
        {"yeah", "yeah", "'y e a", false}, {"yea", "yea", "'y e a", false}, {"yeh", "yeh", "'y e", false}, {"yah", "yah", "'y a", false},
        {"hey", "hey", "'h e j", false}, {"wow", "wow", "'w a w", false}, {"woah", "woah", "'w o", false}, {"whoa", "whoa", "'w o", false},
        {"woh", "woh", "'w o", false}, {"wo", "wo", "'w o", false}, {"wuh", "wuh", "'w u", false}, {"uoh", "uoh", "'w o", false},
        {"uff", "uff", "'u f", false}, {"uf", "uf", "'u f", false}, {"mm", "mm", "'m u m", false}, {"hmm", "hmm", "'m u m", false},
        {"prr", "prr", "'p rr a", false}, {"prra", "prra", "'p rr a", false}, {"brr", "brr", "'b rr u", false}, {"rra", "rra", "'rr a", false},
        {"grr", "grr", "'g rr a", false}, {"skrt", "skrt", "'s k e r t", false}, {"skr", "skr", "'s k e r", false}, {"ay", "ay", "'a j", false},
        {"oh", "oh", "'o", false}, {"ah", "ah", "'a", false}, {"eh", "eh", "'e", false}, {"uh", "uh", "'u", false}, {"ih", "ih", "'i", false},
        // Inglés de la calle y de las canciones
        {"baby", "ba-by", "'b e j-b i", false}, {"babe", "babe", "'b e j b", false}, {"babies", "ba-bies", "'b e j-b i s", false},
        {"party", "par-ty", "'p a r-t i", false}, {"parties", "par-ties", "'p a r-t i s", false}, {"flow", "flow", "'f l o w", false},
        {"flows", "flows", "'f l o w s", false}, {"love", "love", "'l o b", false}, {"lover", "lo-ver", "'l o-b e r", false},
        {"loving", "lo-ving", "'l o-b i n", false}, {"money", "mo-ney", "'m o-n i", false}, {"cash", "cash", "'k a sh", false},
        {"show", "show", "'sh o w", false}, {"shows", "shows", "'sh o w s", false}, {"sexy", "se-xy", "'s e k-s i", false},
        {"crazy", "cra-zy", "'k r e j-s i", false}, {"girl", "girl", "'g e r l", false}, {"girls", "girls", "'g e r l s", false},
        {"boy", "boy", "'b o j", false}, {"boys", "boys", "'b o j s", false}, {"bad", "bad", "'b a d", false}, {"good", "good", "'g u d", false},
        {"night", "night", "'n a j t", false}, {"nights", "nights", "'n a j t s", false}, {"day", "day", "'d e j", false},
        {"days", "days", "'d e j s", false}, {"life", "life", "'l a j f", false}, {"like", "like", "'l a j k", false},
        {"likes", "likes", "'l a j k s", false}, {"fake", "fake", "'f e j k", false}, {"shot", "shot", "'sh o t", false},
        {"shots", "shots", "'sh o t s", false}, {"drink", "drink", "'d r i n k", false}, {"drinks", "drinks", "'d r i n k s", false},
        {"gin", "gin", "'y i n", false}, {"whisky", "whis-ky", "'w i s-k i", false}, {"whiskey", "whis-key", "'w i s-k i", false},
        {"beat", "beat", "'b i t", false}, {"beats", "beats", "'b i t s", false}, {"track", "track", "'t r a k", false},
        {"hit", "hit", "'h i t", false}, {"hits", "hits", "'h i t s", false}, {"star", "star", "'s t a r", false},
        {"stars", "stars", "'s t a r s", false}, {"superstar", "su-per-star", "s u-p e r-'s t a r", false},
        {"rockstar", "rock-star", "'rr o k-s t a r", false}, {"popstar", "pop-star", "'p o p-s t a r", false},
        {"gangsta", "gangs-ta", "'g a n s-t a", false}, {"gangster", "gangs-ter", "'g a n s-t e r", false}, {"gang", "gang", "'g a n", false},
        {"squad", "squad", "'s k w a d", false}, {"crew", "crew", "'k r u", false}, {"team", "team", "'t i m", false},
        {"boss", "boss", "'b o s", false}, {"king", "king", "'k i n", false}, {"kings", "kings", "'k i n s", false},
        {"queen", "queen", "'k w i n", false}, {"queens", "queens", "'k w i n s", false}, {"lady", "la-dy", "'l e j-d i", false},
        {"ladies", "la-dies", "'l e j-d i s", false}, {"brother", "bro-ther", "'b r o-d e r", false}, {"brothers", "bro-thers", "'b r o-d e r s", false},
        {"bro", "bro", "'b r o", false}, {"sister", "sis-ter", "'s i s-t e r", false}, {"friend", "friend", "'f r e n d", false},
        {"friends", "friends", "'f r e n d s", false}, {"sorry", "so-rry", "'s o-rr i", false}, {"please", "please", "'p l i s", false},
        {"thanks", "thanks", "'t e n k s", false}, {"thank", "thank", "'t e n k", false}, {"hello", "he-llo", "h e-'l o w", false},
        {"hi", "hi", "'h a j", false}, {"bye", "bye", "'b a j", false}, {"goodbye", "good-bye", "g u d-'b a j", false},
        {"kiss", "kiss", "'k i s", false}, {"miss", "miss", "'m i s", false}, {"touch", "touch", "'t o ch", false},
        {"body", "bo-dy", "'b o-d i", false}, {"dance", "dance", "'d a n s", false}, {"dancing", "dan-cing", "'d a n-s i n", false},
        {"dancehall", "dance-hall", "'d a n s-h o l", false}, {"cool", "cool", "'k u l", false}, {"nice", "nice", "'n a j s", false},
        {"fashion", "fa-shion", "'f a-sh o n", false}, {"style", "style", "'s t a j l", false}, {"gucci", "gu-cci", "'g u-ch i", false},
        {"louis", "lou-is", "'l u-i s", false}, {"vuitton", "vui-tton", "b w i-'t o n", false}, {"versace", "ver-sa-ce", "b e r-'s a-ch e", false},
        {"rolex", "ro-lex", "'rr o-l e k s", false}, {"nike", "nike", "'n a j k", false}, {"jordan", "jor-dan", "'y o r-d a n", false},
        {"jordans", "jor-dans", "'y o r-d a n s", false}, {"lamborghini", "lam-bor-ghi-ni", "l a m-b o r-'g i-n i", false},
        {"porsche", "por-sche", "'p o r-ch e", false}, {"uber", "u-ber", "'u-b e r", false}, {"whatsapp", "what-sapp", "'w a-s a p", false},
        {"tiktok", "tik-tok", "t i k-'t o k", false}, {"facebook", "face-book", "'f e j s-b u k", false}, {"youtube", "you-tube", "y u-'t u b", false},
        {"netflix", "net-flix", "'n e t-f l i k s", false}, {"online", "on-line", "'o n-l a j n", false}, {"offline", "off-line", "'o f-l a j n", false},
        {"story", "sto-ry", "'s t o-r i", false}, {"stories", "sto-ries", "'s t o-r i s", false}, {"selfie", "sel-fie", "'s e l-f i", false},
        {"selfies", "sel-fies", "'s e l-f i s", false}, {"post", "post", "'p o s t", false}, {"posts", "posts", "'p o s t s", false},
        {"follow", "fo-llow", "'f o-l o w", false}, {"follower", "fo-llo-wer", "'f o-l o-w e r", false}, {"followers", "fo-llo-wers", "'f o-l o-w e r s", false},
        {"link", "link", "'l i n k", false}, {"click", "click", "'k l i k", false}, {"wifi", "wi-fi", "'w i-f i", false},
        {"weekend", "week-end", "'w i-k e n d", false}, {"feeling", "fee-ling", "'f i-l i n", false}, {"feelings", "fee-lings", "'f i-l i n s", false},
        {"mood", "mood", "'m u d", false}, {"vibe", "vibe", "'b a j b", false}, {"vibes", "vibes", "'b a j b s", false},
        {"chill", "chill", "'ch i l", false}, {"chilling", "chi-lling", "'ch i-l i n", false}, {"chillin", "chi-llin", "'ch i-l i n", false},
        {"stress", "stress", "'s t r e s", false}, {"game", "game", "'g e j m", false}, {"gamer", "ga-mer", "'g e j-m e r", false},
        {"over", "o-ver", "'o-b e r", false}, {"play", "play", "'p l e j", false}, {"player", "pla-yer", "'p l e-y e r", false},
        {"stop", "stop", "'s t o p", false}, {"go", "go", "'g o w", false}, {"lets", "lets", "'l e t s", false}, {"let's", "let's", "'l e t s", false},
        {"up", "up", "'a p", false}, {"down", "down", "'d a w n", false}, {"high", "high", "'h a j", false}, {"low", "low", "'l o w", false},
        {"hot", "hot", "'h o t", false}, {"cold", "cold", "'k o l d", false}, {"fire", "fi-re", "'f a j-e r", false}, {"ice", "ice", "'a j s", false},
        {"water", "wa-ter", "'w o-t e r", false}, {"blue", "blue", "'b l u", false}, {"black", "black", "'b l a k", false},
        {"white", "white", "'w a j t", false}, {"gold", "gold", "'g o l d", false}, {"golden", "gol-den", "'g o l-d e n", false},
        {"green", "green", "'g r i n", false}, {"pink", "pink", "'p i n k", false}, {"sky", "sky", "'s k a j", false}, {"moon", "moon", "'m u n", false},
        {"sun", "sun", "'s a n", false}, {"sunshine", "sun-shine", "'s a n-sh a j n", false}, {"summer", "su-mmer", "'s a-m e r", false},
        {"winter", "win-ter", "'w i n-t e r", false}, {"light", "light", "'l a j t", false}, {"lights", "lights", "'l a j t s", false},
        {"dream", "dream", "'d r i m", false}, {"dreams", "dreams", "'d r i m s", false}, {"heart", "heart", "'h a r t", false},
        {"soul", "soul", "'s o w l", false}, {"mind", "mind", "'m a j n d", false}, {"forever", "fo-re-ver", "f o-'r e-b e r", false},
        {"never", "ne-ver", "'n e-b e r", false}, {"ever", "e-ver", "'e-b e r", false}, {"always", "al-ways", "'o l-w e j s", false},
        {"together", "to-ge-ther", "t u-'g e-d e r", false}, {"tonight", "to-night", "t u-'n a j t", false}, {"today", "to-day", "t u-'d e j", false},
        {"now", "now", "'n a w", false}, {"one", "one", "'w a n", false}, {"two", "two", "'t u", false}, {"three", "three", "'t r i", false},
        {"the", "the", "d e", false}, {"you", "you", "'y u", false}, {"your", "your", "y o r", false}, {"we", "we", "'w i", false},
        {"and", "and", "a n", false}, {"of", "of", "o b", false}, {"it", "it", "'i t", false}, {"is", "is", "i s", false}, {"do", "do", "'d u", true},
        {"don't", "don't", "'d o n t", false}, {"dont", "dont", "'d o n t", false}, {"can't", "can't", "'k a n t", false}, {"want", "want", "'w a n t", false},
        {"wanna", "wa-nna", "'w a-n a", false}, {"gonna", "go-nna", "'g o-n a", false}, {"gotta", "go-tta", "'g a-t a", false}, {"need", "need", "'n i d", false},
        {"know", "know", "'n o w", false}, {"say", "say", "'s e j", false}, {"what", "what", "'w a t", false}, {"who", "who", "'h u", false},
        {"why", "why", "'w a j", false}, {"when", "when", "'w e n", false}, {"where", "where", "'w e r", false}, {"how", "how", "'h a w", false},
        {"street", "street", "'s t r i t", false}, {"streets", "streets", "'s t r i t s", false}, {"block", "block", "'b l o k", false},
        {"hood", "hood", "'h u d", false}, {"house", "house", "'h a w s", false}, {"drop", "drop", "'d r o p", false}, {"bass", "bass", "'b e j s", false},
        {"jeans", "jeans", "'y i n s", false}, {"jacket", "ja-cket", "'y a-k e t", false}, {"sneakers", "snea-kers", "'s n i-k e r s", false},
        {"shopping", "sho-pping", "'sh o-p i n", false}, {"single", "sin-gle", "'s i n-g e l", false}, {"singles", "sin-gles", "'s i n-g e l s", false},
        {"crush", "crush", "'k r a sh", false}, {"top", "top", "'t o p", false}, {"number", "num-ber", "'n a m-b e r", false},
        {"champion", "cham-pion", "'ch a m-p j o n", false}, {"full", "full", "'f u l", false}, {"blunt", "blunt", "'b l a n t", false},
        {"weed", "weed", "'w i d", false}, {"kush", "kush", "'k u sh", false}, {"flash", "flash", "'f l a sh", false}, {"zoom", "zoom", "'s u m", false},
        {"room", "room", "'rr u m", false}, {"bedroom", "bed-room", "'b e d-rr u m", false}, {"suite", "suite", "'s w i t", false},
        {"penthouse", "pent-house", "'p e n t-h a w s", false}, {"jet", "jet", "'y e t", false}, {"jacuzzi", "ja-cu-zzi", "y a-'k u-s i", false},
        {"backstage", "back-stage", "'b a k-s t e j ch", false}, {"playlist", "play-list", "'p l e j-l i s t", false}, {"hater", "ha-ter", "'h e j-t e r", false},
        {"haters", "ha-ters", "'h e j-t e r s", false}, {"loser", "lo-ser", "'l u-s e r", false}, {"winner", "wi-nner", "'w i-n e r", false},
        {"killer", "ki-ller", "'k i-l e r", false}, {"dealer", "dea-ler", "'d i-l e r", false}, {"rider", "ri-der", "'rr a j-d e r", false},
        {"freestyle", "free-style", "'f r i-s t a j l", false}, {"swag", "swag", "'s w a g", false}, {"swing", "swing", "'s w i n", false},
        {"happy", "ha-ppy", "'h a-p i", false}, {"birthday", "birth-day", "'b e r-d e j", false}, {"funky", "fun-ky", "'f o n-k i", false},
        {"funk", "funk", "'f o n k", false}, {"jazz", "jazz", "'y a s", false}, {"blues", "blues", "'b l u s", false}, {"techno", "tech-no", "'t e k-n o", false},
        {"hip", "hip", "'h i p", false}, {"hop", "hop", "'h o p", false}, {"mixtape", "mix-tape", "'m i k s-t e j p", false}, {"york", "york", "'y o r k", false},
        {"new", "new", "'n u", false}, {"brooklyn", "brook-lyn", "'b r u k-l i n", false}, {"yes", "yes", "'y e s", false}, {"okay", "o-kay", "o-'k e j", false},
        {"okey", "o-key", "o-'k e j", false}, {"right", "right", "'rr a j t", false}, {"alright", "al-right", "o l-'rr a j t", false},
        {"damn", "damn", "'d a m", false}, {"fuck", "fuck", "'f o k", false}, {"fucking", "fu-cking", "'f o-k i n", false}, {"shit", "shit", "'sh i t", false},
        {"bitch", "bitch", "'b i ch", false}, {"bitches", "bi-tches", "'b i-ch e s", false}, {"work", "work", "'w e r k", false}, {"bae", "bae", "'b e j", false},
        {"daddy", "da-ddy", "'d a-d i", false}, {"shawty", "shaw-ty", "'sh o-t i", false}, {"honey", "ho-ney", "'h a-n i", false},
        {"candy", "can-dy", "'k a n-d i", false}, {"cookie", "coo-kie", "'k u-k i", false}, {"sweet", "sweet", "'s w i t", false},
        {"pretty", "pre-tty", "'p r i-t i", false}, {"beautiful", "beau-ti-ful", "'b j u-t i-f u l", false}, {"young", "young", "'y a n", false},
        {"rich", "rich", "'rr i ch", false}, {"big", "big", "'b i g", false}, {"little", "li-ttle", "'l i-t e l", false}, {"best", "best", "'b e s t", false},
        {"next", "next", "'n e k s t", false}, {"level", "le-vel", "'l e-b e l", false}, {"end", "end", "'e n d", false}, {"back", "back", "'b a k", false},
        {"check", "check", "'ch e k", false}, {"tour", "tour", "'t u r", false}, {"out", "out", "'a w t", false}, {"with", "with", "'w i t", false},
        {"from", "from", "f r o m", false}, {"for", "for", "f o r", false}, {"this", "this", "'d i s", false}, {"that", "that", "'d a t", false},
        {"feel", "feel", "'f i l", false}, {"give", "give", "'g i b", false}, {"take", "take", "'t e j k", false}, {"make", "make", "'m e j k", false},
        {"move", "move", "'m u b", false}, {"shake", "shake", "'sh e j k", false}, {"stay", "stay", "'s t e j", false}, {"away", "a-way", "a-'w e j", false},
        {"again", "a-gain", "a-'g e n", false}, {"wait", "wait", "'w e j t", false}, {"run", "run", "'rr a n", false}, {"alone", "a-lone", "a-'l o w n", false},
        {"lonely", "lone-ly", "'l o w n-l i", false}, {"broken", "bro-ken", "'b r o w-k e n", false}, {"cry", "cry", "'k r a j", false},
        {"smile", "smile", "'s m a j l", false}, {"eyes", "eyes", "'a j s", false}, {"drip", "drip", "'d r i p", false}, {"chain", "chain", "'ch e j n", false},
        {"bling", "bling", "'b l i n", false}, {"designer", "de-sig-ner", "d i-'s a j-n e r", false}, {"outfit", "out-fit", "'a w t-f i t", false},
        {"look", "look", "'l u k", false}, {"booty", "boo-ty", "'b u-t i", false}, {"twerk", "twerk", "'t w e r k", false}, {"sold", "sold", "'s o l d", false},
        {"dj", "d-j", "d i-'y e j", false}, {"mc", "m-c", "e m-'s i", false}, {"hoodie", "hoo-die", "'h u-d i", false}, {"spotlight", "spot-light", "'s p o t-l a j t", false},
        {"streaming", "strea-ming", "'s t r i-m i n", false}, {"trending", "tren-ding", "'t r e n-d i n", false}, {"ticket", "ti-cket", "'t i-k e t", false},
        {"tickets", "ti-ckets", "'t i-k e t s", false}, {"remix", "re-mix", "'rr e-m i k s", false}, {"sexting", "sex-ting", "'s e k s-t i n", false},
        // Nombres que no siguen las reglas
        {"oaxaca", "oa-xa-ca", "w a-'x a-k a", false}, {"hawaiano", "ha-wa-ia-no", "h a-w a-'j a-n o", false}, {"hawaiana", "ha-wa-ia-na", "h a-w a-'j a-n a", false},
        // Se escriben igual que una palabra española
        {"come", "come", "'k a m", true}, {"on", "on", "'o n", false}, {"in", "in", "'i n", false}, {"me", "me", "'m i", true}, {"my", "my", "'m a j", false},
        {"i", "I", "'a j", true}, {"so", "so", "'s o w", true}, {"no", "no", "'n o w", true}, {"time", "time", "'t a j m", true}, {"be", "be", "'b i", true},
        {"are", "are", "'a r", true}, {"live", "live", "'l a j b", true}, {"here", "here", "'h i r", true}, {"red", "red", "'rr e d", true},
        {"can", "can", "'k a n", true}, {"to", "to", "t u", true}, {"all", "all", "'o l", true}, {"real", "real", "'rr i l", true}, {"man", "man", "'m a n", true},
        {"hands", "hands", "'h a n d s", false}, {"put", "put", "'p u t", true}, {"get", "get", "'g e t", false}, {"us", "us", "'a s", true},
        {"face", "face", "'f e j s", false}, {"let", "let", "'l e t", false}, {"a", "a", "a", true}, {"im", "I'm", "'a j m", true}, {"i'm", "I'm", "'a j m", false},
        {"it's", "it's", "'i t s", false}, {"she", "she", "'sh i", false}, {"he", "he", "'h i", true},
    };
    return k;
}

ReadWord fromEntry(const Entry& e) {
    ReadWord w;
    w.foreign = true;
    std::vector<std::string> text(1), phones(1);
    for (const char* p = e.text; *p; ++p) {
        if (*p == '-') text.emplace_back();
        else text.back() += *p;
    }
    for (const char* p = e.phones; *p; ++p) {
        if (*p == '-') phones.emplace_back();
        else phones.back() += *p;
    }
    if (text.size() != phones.size()) return {};
    for (size_t i = 0; i < text.size(); ++i) {
        ReadSyl s;
        s.text = text[i];
        std::string ph = phones[i];
        if (!ph.empty() && ph[0] == '\'') {
            s.weight = 1;
            ph.erase(0, 1);
        }
        std::vector<std::string> list(1);
        for (char c : ph) {
            if (c == ' ') list.emplace_back();
            else list.back() += c;
        }
        size_t v = 0;
        while (v < list.size() && !isVowelPhone(list[v])) ++v;
        if (v == list.size()) return {};
        size_t a = v, b = v + 1;
        // La semivocal tras una consonante es del núcleo («biu»); al principio de la sílaba hace de consonante («web»).
        if (a > 1 && isGlidePhone(list[a - 1])) --a;
        while (b < list.size() && (isVowelPhone(list[b]) || isGlidePhone(list[b]))) ++b;
        s.onset.assign(list.begin(), list.begin() + long(a));
        s.nucleus.assign(list.begin() + long(a), list.begin() + long(b));
        s.coda.assign(list.begin() + long(b), list.end());
        w.text += s.text;
        w.syl.push_back(std::move(s));
    }
    return w;
}

const Entry* entryOf(const std::string& w) {
    static const std::map<std::string, const Entry*> index = [] {
        std::map<std::string, const Entry*> m;
        for (const Entry& e : entries()) m.emplace(e.word, &e);
        return m;
    }();
    const auto it = index.find(w);
    return it == index.end() ? nullptr : it->second;
}

// Abreviaturas de mensaje y otras que se leen enteras.
const std::map<std::string, const char*>& shortForms() {
    static const std::map<std::string, const char*> k = {
        {"q", "que"}, {"k", "que"}, {"xq", "porque"}, {"pq", "porque"}, {"porq", "porque"}, {"x", "por"}, {"tb", "también"}, {"tmb", "también"},
        {"bb", "bebé"}, {"tqm", "te quiero mucho"}, {"xfa", "por fa"}, {"dnd", "donde"}, {"cdo", "cuando"}, {"d", "de"}, {"msj", "mensaje"},
        {"ntp", "no te preocupes"}, {"sr", "señor"}, {"sra", "señora"}, {"srta", "señorita"}, {"dr", "doctor"}, {"dra", "doctora"}, {"etc", "etcétera"},
        {"wpp", "whatsapp"}, {"wsp", "whatsapp"}, {"aki", "aquí"}, {"kiero", "quiero"}};
    return k;
}

const char* letterName(char32_t c, Accent a) {
    switch (plainOf(c)) {
        case U'a': return "a"; case U'b': return "be"; case U'c': return "ce"; case U'd': return "de"; case U'e': return "e"; case U'f': return "efe";
        case U'g': return "ge"; case U'h': return "hache"; case U'i': return "i"; case U'j': return "jota"; case U'k': return "ka"; case U'l': return "ele";
        case U'm': return "eme"; case U'n': return "ene"; case U'ñ': return "eñe"; case U'o': return "o"; case U'p': return "pe"; case U'q': return "cu";
        case U'r': return "erre"; case U's': return "ese"; case U't': return "te"; case U'u': return "u"; case U'v': return a == Accent::Spain ? "uve" : "ve";
        case U'w': return a == Accent::Spain ? "uve doble" : "doble u"; case U'x': return "equis"; case U'y': return a == Accent::Spain ? "i griega" : "ye";
        case U'z': return "zeta";
        default: return "";
    }
}

std::vector<Text> splitWords(const std::string& s) {
    std::vector<Text> out(1);
    for (char32_t c : toText32(s)) {
        if (c == U' ') out.emplace_back();
        else out.back() += c;
    }
    std::erase_if(out, [](const Text& t) { return t.empty(); });
    return out;
}

bool hasVowel(const Text& w) {
    for (size_t i = 0; i < w.size(); ++i)
        if (isVowelLetter(w[i]) || (lowerOf(w[i]) == U'y' && (i + 1 == w.size() || !isVowelLetter(w[i + 1])))) return true;
    return false;
}

// Señales de que una palabra no es española: combinaciones y finales que el español no tiene.
bool looksForeign(const Text& w) {
    static const std::vector<const char32_t*> inside = {U"sh", U"th", U"ph", U"ck", U"ght", U"tt", U"pp", U"ff", U"ss", U"bb", U"dd", U"gg", U"zz", U"kk", U"mm",
                                                        U"wh", U"wr", U"ew", U"aw", U"ow", U"yn", U"ym", U"ey"};
    for (const char32_t* s : inside)
        if (w.find(s) != Text::npos && !(w.size() <= 4 && w.find(U"ey") != Text::npos) && w.rfind(U"desh", 0) != 0) {
            // «reyes», «leyenda», «mayúscula»: la ye entre vocales sí es española.
            const size_t y = w.find(U"ey");
            if (Text(s) == U"ey" && (y + 2 >= w.size() || isVowelLetter(w[y + 2]))) continue;
            return true;
        }
    if (w.size() < 3) return false;
    const char32_t a = w[w.size() - 1], b = w[w.size() - 2];
    if (!isVowelLetter(a) && !isVowelLetter(b) && a != U's' && b != U'y') return true;                   // acaba en dos consonantes
    if (a == U'y' && !isVowelLetter(b)) return true;                                                      // «happy»
    if (w[0] == U's' && !isVowelLetter(w[1]) && w[1] != U'h') return true;                                 // «stop»
    if (w.find(U"oo") != Text::npos && w.rfind(U"coo", 0) != 0 && w.rfind(U"zoo", 0) != 0 && w.find(U"alcoho") == Text::npos) return true;
    if (w.find(U'w') != Text::npos && w[0] != U'w') return true;
    return false;
}

// Escribe como suena, más o menos, una palabra inglesa: lo justo para que una voz española la cante. Es una
// aproximación y se avisa.
Text respell(const Text& w) {
    static const std::vector<std::pair<const char32_t*, const char32_t*>> rules = {
        {U"ought", U"ot"}, {U"aught", U"ot"}, {U"ight", U"ait"}, {U"eigh", U"ei"}, {U"ough", U"of"}, {U"tion", U"shon"}, {U"sion", U"shon"}, {U"ture", U"cher"},
        {U"tch", U"ch"}, {U"sch", U"sk"}, {U"ch", U"ch"}, {U"sh", U"sh"}, {U"ck", U"k"}, {U"ph", U"f"}, {U"th", U"d"}, {U"wh", U"w"}, {U"wr", U"r"}, {U"kn", U"n"}, {U"ee", U"i"}, {U"ea", U"i"},
        {U"oo", U"u"}, {U"ou", U"au"}, {U"ow", U"ou"}, {U"aw", U"o"}, {U"ew", U"iu"}, {U"oa", U"ou"}, {U"ai", U"ei"}, {U"ay", U"ei"}, {U"ey", U"i"}, {U"ng", U"n"},
        {U"tt", U"t"}, {U"pp", U"p"}, {U"ff", U"f"}, {U"ss", U"s"}, {U"bb", U"b"}, {U"dd", U"d"}, {U"gg", U"g"}, {U"zz", U"s"}, {U"mm", U"m"}, {U"nn", U"n"},
        {U"kk", U"k"}, {U"ll", U"l"}, {U"cc", U"k"}, {U"qu", U"ku"}, {U"j", U"y"}};
    Text out;
    for (size_t i = 0; i < w.size();) {
        bool done = false;
        for (const auto& [from, to] : rules) {
            const Text f = from;
            if (w.compare(i, f.size(), f) != 0) continue;
            if (f == U"th" && i == 0 && w.size() > 3) out += U"t";
            else out += to;
            i += f.size();
            done = true;
            break;
        }
        if (done) continue;
        const char32_t c = w[i];
        const bool last = i + 1 == w.size();
        if (c == U'e' && last && i >= 2 && !isVowelLetter(w[i - 1])) {
            // «smile», «face»: la e del final no suena y alarga la de antes.
            size_t v = out.size();
            while (v > 0 && !isVowelLetter(out[v - 1])) --v;
            if (v > 0) {
                const char32_t x = out[v - 1];
                if (x == U'i') out.replace(v - 1, 1, U"ai");
                else if (x == U'a') out.replace(v - 1, 1, U"ei");
                else if (x == U'o') out.replace(v - 1, 1, U"ou");
            }
            if (!out.empty() && out.back() == U'c') out.back() = U's';
        } else if (c == U'y' && !last && i > 0 && !isVowelLetter(w[i + 1])) out += U'i';
        else if (c == U'y' && last && i > 0 && !isVowelLetter(w[i - 1])) out += out.size() <= 2 ? U"ai" : U"i";
        else if (c == U'u' && i > 0 && !last && !isVowelLetter(w[i - 1]) && !isVowelLetter(w[i + 1]) && (i + 2 == w.size() || !isVowelLetter(w[i + 2]))) out += U'a';
        else if (c == U'h' && i > 0) {}
        else if (c == U'k' && !last && plainOf(w[i + 1]) != U'e' && plainOf(w[i + 1]) != U'i') out += U'k';
        else out += c;
        ++i;
    }
    return out;
}

// «jajaja», «jejeje», «hahaha», «ajajá»: cada golpe es una sílaba.
bool laugh(const Text& w, ReadWord& out) {
    if (w.size() < 4) return false;
    const char32_t v = plainOf(w[1]);
    if ((w[0] != U'j' && w[0] != U'h') || !isVowelLetter(v)) return false;
    size_t n = 0;
    for (size_t i = 0; i < w.size(); ++i) {
        const char32_t want = i % 2 ? v : w[0];
        if (plainOf(w[i]) != want) return false;
        n += i % 2;
    }
    n = std::min<size_t>(n, 6);
    out = {};
    for (size_t i = 0; i < n; ++i) {
        ReadSyl s;
        s.text = toUtf8(w.substr(i * 2, 2));
        s.onset = {w[0] == U'j' ? "x" : "h"};
        s.nucleus = {toUtf8(Text(1, v))};
        s.weight = i == 0 ? 0.6f : 0.3f;
        out.text += s.text;
        out.syl.push_back(std::move(s));
    }
    return true;
}

// Letras alargadas: «nooo» es «no» sostenido, «brrrr» es «brr».
Text shorten(const Text& w, bool& stretched) {
    Text out;
    for (size_t i = 0; i < w.size();) {
        size_t j = i;
        while (j < w.size() && plainOf(w[j]) == plainOf(w[i])) ++j;
        const size_t n = j - i;
        const bool vowel = isVowelLetter(w[i]);
        if (n >= 3) {
            // Si alguna lleva tilde se queda esa.
            char32_t keep = w[i];
            for (size_t k = i; k < j; ++k)
                if (lowerOf(w[k]) != plainOf(w[k])) keep = w[k];
            const char32_t l = lowerOf(w[i]);
            out += Text(!vowel && (l == U'r' || l == U'm') ? 2 : 1, keep);
            stretched = stretched || vowel || l == U'm' || l == U'r';
        } else {
            out += w.substr(i, n);
        }
        i = j;
    }
    // Dos iguales al final («holaa», «síí») también son una alargada; «leer» o «zoo» no.
    if (out.size() > 2 && isVowelLetter(out.back()) && plainOf(out[out.size() - 2]) == plainOf(out.back()) && plainOf(out.back()) != U'o' && plainOf(out.back()) != U'e') {
        out.pop_back();
        stretched = true;
    }
    return out;
}

void addNotice(std::vector<Notice>* v, NoticeKind k, int source, const std::string& word, const std::string& text) {
    if (!v) return;
    for (const Notice& n : *v)
        if (n.kind == k && n.word == word) return;   // una vez por palabra
    Notice n;
    n.kind = k;
    n.source = source;
    n.word = word;
    n.text = text;
    v->push_back(std::move(n));
}

void weigh(ReadWord& w, const std::string& lower) {
    const float k = wordWeight(lower);
    for (ReadSyl& s : w.syl) s.weight *= k;
}

// Una palabra de letras, ya limpia.
ReadWord readPlain(const Text& w, bool english, Accent accent, int source, std::vector<Notice>* notices) {
    const Text low = lowered(w);
    const std::string key = toUtf8(low);
    ReadWord out;
    if (laugh(low, out)) return out;
    if (const Entry* e = entryOf(key); e && (!e->spanishToo || english)) {
        out = fromEntry(*e);
        // Se enseña con las mayúsculas de la persona.
        const bool all = w.size() > 1 && std::all_of(w.begin(), w.end(), [](char32_t c) { return !isLetter(c) || isUpper(c); });
        for (size_t k = 0; k < out.syl.size(); ++k) {
            Text t = toText32(out.syl[k].text);
            for (size_t i = 0; i < t.size(); ++i)
                if (all || (k == 0 && i == 0 && isUpper(w[0]))) t[i] = upperOf(t[i]);
            out.syl[k].text = toUtf8(t);
        }
        out.text = toUtf8(w);
        const float k = wordWeight(key);
        for (ReadSyl& s : out.syl) s.weight *= std::max(k, 0.62f);
        return out;
    }
    if (looksForeign(low)) {
        const Text r = respell(low);
        ReadWord said = splitSpanish(r, accent, r.size() > 3 ? 0 : -1);
        if (!said.syl.empty()) {
            // Las sílabas son las de como suena; se enseñan como se han leído.
            addNotice(notices, NoticeKind::Guess, source, toUtf8(w),
                      "«" + toUtf8(w) + "» no es española ni está entre las que conozco: la canto «" + toUtf8(r) + "». Si no suena así, escríbela como se pronuncia.");
            said.text = toUtf8(w);
            said.foreign = true;
            return said;
        }
    }
    out = splitSpanish(w, accent);
    weigh(out, key);
    return out;
}

void push(std::vector<ReadWord>& out, ReadWord w) {
    if (!w.syl.empty()) out.push_back(std::move(w));
}

bool feminineNoun(const Text& next) {
    const Text n = lowered(next);
    if (n.empty()) return false;
    for (const char32_t* s : {U"noche", U"vez", U"veces", U"mujer", U"calle", U"canción", U"canciones", U"razón", U"razones", U"flor", U"luz", U"luces", U"clase", U"mano"})
        if (n.rfind(s, 0) == 0) return true;
    for (const char32_t* s : {U"día", U"problema", U"idioma", U"mapa", U"planeta", U"tema", U"gánster"})
        if (n.rfind(s, 0) == 0) return false;
    size_t e = n.size();
    while (e > 0 && !isLetter(n[e - 1])) --e;
    if (e > 1 && n[e - 1] == U's') --e;
    return e > 1 && n[e - 1] == U'a';
}

}  // namespace

std::string dictionaryProblem() {
    static const std::set<std::string> alphabet = {"a", "e", "i", "o", "u", "j", "w", "p", "b", "t", "d", "k", "g", "f", "s", "z", "x", "ch", "y", "m", "n", "ny", "l", "r", "rr", "sh", "h"};
    std::set<std::string> seen;
    for (const Entry& e : entries()) {
        const ReadWord w = fromEntry(e);
        if (w.syl.empty() || !seen.insert(e.word).second) return e.word;
        for (const ReadSyl& s : w.syl)
            for (const auto* part : {&s.onset, &s.nucleus, &s.coda})
                for (const std::string& p : *part)
                    if (!alphabet.count(p)) return std::string(e.word) + ": " + p;
    }
    return {};
}

bool clearlyEnglish(const Text& token) {
    Text w;
    for (char32_t c : token)
        if (isLetter(c) || c == U'\'' || c == U'’') w += c == U'’' ? U'\'' : lowerOf(c);
    static const std::set<Text> both = {U"bar", U"club", U"rap", U"trap", U"oh", U"ah", U"eh", U"uh", U"ay", U"uf", U"uff", U"mm", U"bro"};
    if (both.count(w)) return false;
    const Entry* e = entryOf(toUtf8(w));
    return e && !e->spanishToo;
}

std::string numberWords(long long n, bool feminine, bool beforeNoun) {
    static const char* small[] = {"cero", "uno", "dos", "tres", "cuatro", "cinco", "seis", "siete", "ocho", "nueve", "diez", "once", "doce", "trece", "catorce", "quince",
                                  "dieciséis", "diecisiete", "dieciocho", "diecinueve", "veinte", "veintiuno", "veintidós", "veintitrés", "veinticuatro", "veinticinco",
                                  "veintiséis", "veintisiete", "veintiocho", "veintinueve"};
    static const char* tens[] = {"", "", "", "treinta", "cuarenta", "cincuenta", "sesenta", "setenta", "ochenta", "noventa"};
    static const char* hundreds[] = {"", "ciento", "doscientos", "trescientos", "cuatrocientos", "quinientos", "seiscientos", "setecientos", "ochocientos", "novecientos"};
    if (n < 0) return "menos " + numberWords(-n, feminine, beforeNoun);
    if (n >= 1000000000000LL) return "";
    const auto one = [&](const char* masc, const char* shortForm, const char* fem) { return std::string(feminine ? fem : beforeNoun ? shortForm : masc); };
    if (n < 30) {
        if (n == 1) return one("uno", "un", "una");
        if (n == 21) return one("veintiuno", "veintiún", "veintiuna");
        return small[n];
    }
    if (n < 100) return std::string(tens[n / 10]) + (n % 10 ? " y " + numberWords(n % 10, feminine, beforeNoun) : "");
    if (n < 1000) {
        if (n == 100) return "cien";
        std::string h = hundreds[n / 100];
        if (feminine && n >= 200) h.replace(h.size() - 2, 2, "as");
        return h + (n % 100 ? " " + numberWords(n % 100, feminine, beforeNoun) : "");
    }
    if (n < 1000000) return (n / 1000 == 1 ? "mil" : numberWords(n / 1000, feminine, true) + " mil") + (n % 1000 ? " " + numberWords(n % 1000, feminine, beforeNoun) : "");
    return (n / 1000000 == 1 ? "un millón" : numberWords(n / 1000000, false, true) + " millones") + (n % 1000000 ? " " + numberWords(n % 1000000, feminine, beforeNoun) : "");
}

namespace {

// Cifras con lo que llevan pegado: 24/7, 3:45, 1.000, 2,5, 50%, 100k, 1ro, 90's, $20.
std::string sayDigits(const Text& t, const Text& next, int source, std::vector<Notice>* notices) {
    const std::string shown = toUtf8(t);
    std::vector<long long> v;
    std::vector<size_t> width;
    std::vector<char32_t> sep;
    Text before, after;
    size_t i = 0;
    while (i < t.size() && !isDigit(t[i])) before += t[i++];
    while (i < t.size() && isDigit(t[i])) {
        long long n = 0;
        size_t w = 0;
        while (i < t.size() && isDigit(t[i])) {
            if (w < 13) n = n * 10 + int(t[i] - U'0');
            ++i;
            ++w;
        }
        v.push_back(n);
        width.push_back(w);
        if (i + 1 < t.size() && isDigit(t[i + 1]) && (t[i] == U'/' || t[i] == U':' || t[i] == U'.' || t[i] == U',' || t[i] == U'-')) sep.push_back(t[i++]);
        else break;
    }
    after = lowered(t.substr(i));
    if (v.empty()) return {};
    // Puntos de millar: todos los grupos de después tienen tres cifras.
    bool thousands = !sep.empty() && width[0] <= 3;
    for (size_t k = 0; k < sep.size(); ++k) thousands = thousands && (sep[k] == U'.' || sep[k] == U',') && sep[k] == sep[0] && width[k + 1] == 3;
    if (thousands) {
        long long n = 0;
        for (long long x : v) n = n * 1000 + x;
        v.assign(1, n);
        sep.clear();
    }
    const bool noun = !next.empty() && isLetter(next[0]), fem = noun && feminineNoun(next);
    std::string out;
    for (size_t k = 0; k < v.size(); ++k) {
        const bool last = k + 1 == v.size();
        if (k > 0) out += sep[k - 1] == U'.' ? " punto " : sep[k - 1] == U',' ? " coma " : (sep[k - 1] == U':' ? (v[k] == 0 ? "" : " y ") : " ");
        if (k > 0 && sep[k - 1] == U':' && v[k] == 0) continue;
        const std::string w = numberWords(v[k], last && fem, last && noun);
        if (w.empty()) return {};
        // Un número de teléfono o una clave se dice cifra a cifra.
        if (width[k] > 1 && t[0] == U'0') {
            for (size_t d = 0; d < width[k] && d < t.size(); ++d)
                if (isDigit(t[d])) out += std::string(d ? " " : "") + numberWords(int(t[d] - U'0'), false, false);
        } else {
            out += w;
        }
    }
    for (char32_t c : before) {
        if (c == U'#') out = "número " + out;
        else if (c == U'+') out = "más " + out;
        else if (c == U'-') out = "menos " + out;
    }
    const bool dollar = before.find(U'$') != Text::npos || after.find(U'$') != Text::npos;
    if (dollar) {
        out += " dólares";
        addNotice(notices, NoticeKind::Guess, source, shown, "«" + shown + "» lo canto «" + out + "». Si son pesos, escríbelo con letras.");
    }
    if (before.find(U'€') != Text::npos || after.find(U'€') != Text::npos) out += " euros";
    if (after.find(U'%') != Text::npos) out += " por ciento";
    Text tail;
    for (char32_t c : after)
        if (isLetter(c) || c == U'º' || c == U'ª') tail += c;
    if (tail == U"k") {
        out += " mil";
        addNotice(notices, NoticeKind::Guess, source, shown, "«" + shown + "» lo canto «" + out + "». Si no es así, escríbelo con letras.");
    } else if (tail == U"m") out += " millones";
    else if (tail == U"º" || tail == U"ª" || tail == U"ro" || tail == U"ra" || tail == U"er" || tail == U"do" || tail == U"da" || tail == U"to" || tail == U"ta") {
        static const char* ord[] = {"", "primer", "segund", "tercer", "cuart", "quint", "sext", "séptim", "octav", "noven", "décim"};
        if (v[0] >= 1 && v[0] <= 10) {
            const bool f = tail == U"ª" || tail.back() == U'a';
            out = ord[v[0]];
            if (!(tail == U"er")) out += f ? "a" : "o";
        }
    } else if (!tail.empty() && tail != U"s" && tail != U"h") {
        out += " " + toUtf8(tail);
    }
    return out;
}

}  // namespace

std::vector<ReadWord> readToken(const Text& token, const Text& next, bool english, bool caps, Accent accent, int source, std::vector<Notice>* notices) {
    std::vector<ReadWord> out;
    // Lo que rodea a la palabra: la puntuación de detrás marca una pausa.
    bool pause = false, letters = false, digits = false;
    Text w;
    size_t end = token.size();
    while (end > 0 && !isLetter(token[end - 1]) && !isDigit(token[end - 1])) {
        const char32_t c = token[end - 1];
        if (c == U'\'' || c == U'’' || c == U'%' || c == U'$' || c == U'€' || c == U'º' || c == U'ª') break;
        if (c == U',' || c == U'.' || c == U';' || c == U':' || c == U'!' || c == U'?' || c == U'…' || c == U'-' || c == U'–' || c == U'—' || c == U'/') pause = true;
        --end;
    }
    Text weird;
    for (size_t i = 0; i < end; ++i) {
        const char32_t c = token[i];
        if (isLetter(c)) letters = true;
        if (isDigit(c)) digits = true;
        if (isLetter(c) || isDigit(c) || c == U'\'' || c == U'’' || c == U'-' || c == U'/' || c == U':' || c == U'.' || c == U',' || c == U'%' || c == U'$' || c == U'€' || c == U'#' ||
            c == U'+' || c == U'&' || c == U'@' || c == U'º' || c == U'ª')
            w += c == U'’' ? U'\'' : c;
    }
    for (char32_t c : token)
        if (c > 0x7F && !isLetter(c) && c != U'’' && c != U'€' && c != U'º' && c != U'ª' && c != U'¿' && c != U'¡' && c != U'«' && c != U'»' && c != U'“' && c != U'”' && c != U'‘' && c != U'…' && c != U'–' && c != U'—' && c != 0xFE0F && c != 0x200D && c != 0xA0)
            weird += c;
    if (!weird.empty())
        addNotice(notices, NoticeKind::Unreadable, source, toUtf8(weird), "«" + toUtf8(weird) + "» no se puede cantar: lo salto.");
    const auto finish = [&] {
        if (pause && !out.empty()) out.back().pause = true;
        return out;
    };
    if (!letters && !digits) {
        if (w == U"&") push(out, readPlain(U"y", false, accent, source, notices));
        else if (w == U"+") push(out, readPlain(U"más", false, accent, source, notices));
        else if (w == U"%") {
            push(out, readPlain(U"por", false, accent, source, notices));
            push(out, readPlain(U"ciento", false, accent, source, notices));
        }
        return finish();
    }
    if (digits) {
        // «R2D2», «MP3»: letras y cifras mezcladas; primero las letras de delante.
        size_t k = 0;
        while (k < w.size() && isLetter(w[k])) ++k;
        if (k > 0) {
            for (ReadWord& r : readToken(w.substr(0, k), U"", english, caps, accent, source, notices)) out.push_back(std::move(r));
            w = w.substr(k);
            if (!w.empty() && w[0] == U'-') w.erase(0, 1);
        }
        const std::string said = sayDigits(w, next, source, notices);
        if (said.empty()) {
            addNotice(notices, NoticeKind::Unreadable, source, toUtf8(token), "No sé leer el número «" + toUtf8(token) + "»: escríbelo con letras.");
            return finish();
        }
        for (const Text& t : splitWords(said)) push(out, readPlain(t, false, accent, source, notices));
        return finish();
    }
    // Con guion o barra en medio son varias palabras: «oh-oh», «ex-novio», «y/o».
    for (char32_t s : {U'-', U'/', U'.', U',', U':'}) {
        const size_t at = w.find(s);
        if (at == Text::npos) continue;
        if (at > 0) {
            for (ReadWord& r : readToken(w.substr(0, at), w.substr(at + 1), english, caps, accent, source, notices)) out.push_back(std::move(r));
            if (s == U',' && !out.empty()) out.back().pause = true;
        }
        if (at + 1 < w.size())
            for (ReadWord& r : readToken(w.substr(at + 1), next, english, caps, accent, source, notices)) out.push_back(std::move(r));
        return finish();
    }
    std::erase_if(w, [](char32_t c) { return !isLetter(c) && c != U'\''; });
    // «pa'», «to'», «na'»: el apóstrofo es una letra que no se dice.
    const std::string raw = toUtf8(lowered(w));
    if (const Entry* e = entryOf(raw); e && w.find(U'\'') != Text::npos) {
        push(out, readPlain(w, true, accent, source, notices));
        return finish();
    }
    const bool cut = !w.empty() && w.back() == U'\'';
    Text bare;
    for (char32_t c : w)
        if (c != U'\'') bare += c;
    if (bare.empty()) return finish();
    bool stretched = false;
    Text word = shorten(bare, stretched);
    if (!english && !cut && !entryOf(toUtf8(lowered(word)))) {
        const std::string was = toUtf8(word);
        if (restoreAccent(word, next)) addNotice(notices, NoticeKind::Accents, source, was, toUtf8(word));
    }
    const Text low = lowered(word);
    const std::string key = toUtf8(low);
    // Siglas: mayúsculas en una línea que no lo está, cortas y que no se pueden leer como palabra.
    size_t up = 0;
    for (char32_t c : bare) up += isUpper(c) ? 1 : 0;
    const bool acronym = !caps && up == bare.size() && bare.size() >= 2 && bare.size() <= 5 && !entryOf(key);
    static const std::set<std::string> spelledOut = {"tv", "usa", "pr", "rd", "nba", "fbi", "gps", "bmw", "lgtb", "cd", "dvd", "pc", "eeuu", "suv", "cnn", "atm"};
    if ((acronym && (!hasVowel(low) || spelledOut.count(key)) && key != "usa") || (!hasVowel(low) && spelledOut.count(key))) {
        std::string said;
        for (char32_t c : bare) said += (said.empty() ? "" : " ") + std::string(letterName(c, accent));
        if (key == "eeuu") said = "estados unidos";
        for (const Text& t : splitWords(said)) {
            ReadWord r = splitSpanish(t, accent);
            for (ReadSyl& s : r.syl) s.weight *= 0.62f;
            push(out, std::move(r));
        }
        if (!out.empty())   // la última letra es la que lleva el acento de la sigla: «be eme UVE»
            for (ReadSyl& s : out.back().syl) s.weight = s.weight > 0 ? 1.0f : 0.0f;
        return finish();
    }
    if (const auto it = shortForms().find(key); it != shortForms().end() && (bare.size() > 1 || !caps)) {
        // Una letra suelta en mayúscula («plan B») es su nombre.
        if (bare.size() == 1 && isUpper(bare[0])) {
            push(out, splitSpanish(toText32(letterName(bare[0], accent)), accent));
            return finish();
        }
        for (const Text& t : splitWords(it->second)) push(out, readPlain(t, false, accent, source, notices));
        return finish();
    }
    if (!hasVowel(low) && !entryOf(key)) {
        if (bare.size() == 1) {
            push(out, splitSpanish(toText32(letterName(bare[0], accent)), accent));
            return finish();
        }
        addNotice(notices, NoticeKind::Unreadable, source, toUtf8(bare), "«" + toUtf8(bare) + "» no tiene vocales y no se puede cantar: lo salto. Escríbelo como suena.");
        return finish();
    }
    ReadWord r;
    if (cut) {
        // Las que pierden una de final son agudas («verda'» es «verdad»); las que pierden una ese, no («vamo'»).
        static const std::set<std::string> lostD = {"verda", "ciuda", "soleda", "eda", "amista", "realida", "felicida", "humilda", "mita", "volunta", "liberta", "calida", "maldá",
                                                    "maldad", "bonda", "socieda", "enfermeda", "oscurida", "navida", "salu", "actitu", "juventu", "paré", "pare"};
        r = splitSpanish(word, accent, lostD.count(key) ? -2 : -1);
        weigh(r, key == "to" || key == "na" ? key + "'" : key);
    } else {
        r = readPlain(word, english, accent, source, notices);
    }
    if (stretched && !r.syl.empty()) {
        // La sílaba alargada es la que tenía la vocal repetida; si no se sabe, la última.
        size_t which = r.syl.size() - 1;
        for (size_t i = 0; i + 2 < bare.size(); ++i)
            if (isVowelLetter(bare[i]) && plainOf(bare[i]) == plainOf(bare[i + 1]) && plainOf(bare[i]) == plainOf(bare[i + 2])) {
                size_t letters2 = 0;
                bool dummy = false;
                const size_t pos = shorten(bare.substr(0, i + 3), dummy).size();
                for (size_t k = 0; k < r.syl.size(); ++k) {
                    letters2 += toText32(r.syl[k].text).size();
                    if (pos <= letters2) {
                        which = k;
                        break;
                    }
                }
                break;
            }
        r.syl[which].stretch = true;
        r.syl[which].weight = std::max(r.syl[which].weight, 0.62f);
    }
    push(out, std::move(r));
    return finish();
}

}  // namespace surge::song

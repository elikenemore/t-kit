// The words and questions of the guest games. Only things that are certain and stay true. In the lists the right answer comes first.
#include <string.h>
#include "guest_engine.h"

namespace guest {
struct Quiz { const char *text, *options[4]; };
static const Quiz GENERAL[] = {
  {"How many minutes are in two hours?", {"120", "90", "100", "140"}},
  {"What color do you get when you mix blue and yellow paint?", {"Green", "Orange", "Purple", "Brown"}},
  {"How many sides does a hexagon have?", {"6", "5", "7", "8"}},
  {"Which month has the fewest days?", {"February", "April", "June", "November"}},
  {"How many letters does the English alphabet have?", {"26", "24", "25", "28"}},
  {"What is the Roman numeral for ten?", {"X", "V", "L", "C"}},
  {"How many degrees are in a right angle?", {"90", "45", "60", "180"}},
  {"What is half of 250?", {"125", "120", "130", "150"}},
  {"Where does the sun come up?", {"In the east", "In the west", "In the north", "In the south"}},
  {"How many years are in a century?", {"100", "10", "50", "1000"}},
  {"How many zeros does one million have?", {"6", "5", "7", "9"}},
  {"What does a compass help you do?", {"Find north", "Measure heat", "Tell the time", "Weigh things"}},
  {"Which day comes two days after Monday?", {"Wednesday", "Tuesday", "Thursday", "Friday"}},
  {"How many dots are on all six sides of a die together?", {"21", "18", "20", "24"}},
  {"Which of these is a prime number?", {"17", "15", "21", "27"}},
  {"What does a thermometer measure?", {"Temperature", "Weight", "Speed", "Distance"}},
  {"How many hours are in a week?", {"168", "144", "156", "172"}},
  {"Who painted the Mona Lisa?", {"Leonardo da Vinci", "Pablo Picasso", "Vincent van Gogh", "Claude Monet"}},
  {"How many is a baker's dozen?", {"13", "11", "12", "14"}},
  {"What does www stand for in a web address?", {"World Wide Web", "Wide World Wires", "World Web Window", "Web Without Wires"}},
  {"Who wrote \"Romeo and Juliet\"?", {"William Shakespeare", "Charles Dickens", "Jane Austen", "Mark Twain"}},
};
static const Quiz MOVIES[] = {
  {"What kind of fish is Nemo?", {"A clownfish", "A goldfish", "A pufferfish", "A catfish"}},
  {"What is Simba's father called in \"The Lion King\"?", {"Mufasa", "Scar", "Rafiki", "Zazu"}},
  {"What is the cowboy in \"Toy Story\" called?", {"Woody", "Buzz", "Rex", "Andy"}},
  {"What is the name of Harry Potter's owl?", {"Hedwig", "Errol", "Scabbers", "Fawkes"}},
  {"Who loses a glass slipper at the ball?", {"Cinderella", "Snow White", "Ariel", "Rapunzel"}},
  {"What color are the Minions?", {"Yellow", "Green", "Blue", "Orange"}},
  {"What does SpongeBob live in?", {"A pineapple", "A coconut", "A teapot", "A shoe"}},
  {"Who lives in a swamp and has a talking donkey as a friend?", {"Shrek", "Gru", "Hagrid", "Olaf"}},
  {"What is Elsa's sister called in \"Frozen\"?", {"Anna", "Ariel", "Moana", "Belle"}},
  {"Which ship are Jack and Rose on?", {"The Titanic", "The Black Pearl", "The Nautilus", "The Mayflower"}},
  {"Who is Luke Skywalker's father?", {"Darth Vader", "Yoda", "Han Solo", "Obi-Wan Kenobi"}},
  {"What does E.T. want to do?", {"Phone home", "Buy a bike", "Become king", "Learn to swim"}},
  {"What kind of animal is Remy, the cook in \"Ratatouille\"?", {"A rat", "A cat", "A rabbit", "A frog"}},
  {"Which yellow family lives in Springfield?", {"The Simpsons", "The Flintstones", "The Jetsons", "The Addams"}},
  {"Which superhero is really Bruce Wayne?", {"Batman", "Superman", "Iron Man", "Spider-Man"}},
  {"What bit Peter Parker?", {"A spider", "A bat", "A snake", "A wolf"}},
  {"What do the scientists bring back in \"Jurassic Park\"?", {"Dinosaurs", "Dragons", "Mammoths", "Dodos"}},
  {"Which poisoned fruit does Snow White bite into?", {"An apple", "A pear", "A peach", "A cherry"}},
  {"Whose nose grows when he tells a lie?", {"Pinocchio", "Peter Pan", "Aladdin", "Dumbo"}},
  {"How many dwarfs live with Snow White?", {"7", "5", "6", "8"}},
  {"What does Dory have trouble with in \"Finding Nemo\"?", {"Remembering things", "Swimming", "Seeing in the dark", "Making friends"}},
};
static const Quiz MUSIC[] = {
  {"How many strings does a normal guitar have?", {"6", "4", "5", "8"}},
  {"How many keys does a full-size piano have?", {"88", "66", "76", "100"}},
  {"Which of these is a woodwind instrument?", {"Clarinet", "Trumpet", "Violin", "Tuba"}},
  {"Which band were John, Paul, George and Ringo in?", {"The Beatles", "Queen", "Abba", "The Rolling Stones"}},
  {"Who is called the King of Pop?", {"Michael Jackson", "Elvis Presley", "Prince", "Stevie Wonder"}},
  {"Who is called the King of Rock and Roll?", {"Elvis Presley", "Chuck Berry", "Johnny Cash", "Michael Jackson"}},
  {"How many strings does a violin have?", {"4", "3", "5", "6"}},
  {"Who could no longer hear when he finished his Ninth Symphony?", {"Beethoven", "Mozart", "Bach", "Vivaldi"}},
  {"Who wrote \"The Four Seasons\"?", {"Vivaldi", "Mozart", "Chopin", "Beethoven"}},
  {"What do you call two people singing together?", {"A duet", "A trio", "A solo", "A choir"}},
  {"Which country does the band Abba come from?", {"Sweden", "Norway", "Denmark", "Germany"}},
  {"What does \"forte\" mean in music?", {"Loud", "Soft", "Slow", "Fast"}},
  {"Which of these do you play with a bow?", {"Cello", "Flute", "Trombone", "Piano"}},
  {"Which instrument has a slide?", {"Trombone", "Trumpet", "Oboe", "Banjo"}},
  {"Which band made \"Bohemian Rhapsody\"?", {"Queen", "The Beatles", "Abba", "U2"}},
  {"Which country is famous for bagpipes?", {"Scotland", "Spain", "Sweden", "Poland"}},
  {"What does a conductor hold in one hand?", {"A baton", "A drumstick", "A bow", "A bell"}},
  {"Which of these do you play by hitting it?", {"Xylophone", "Flute", "Accordion", "Harmonica"}},
  {"How many musicians are in a quartet?", {"4", "3", "5", "8"}},
  {"How many lines does a music staff have?", {"5", "4", "6", "7"}},
  {"What is the highest singing voice called?", {"Soprano", "Alto", "Tenor", "Bass"}},
};
static const Quiz SCIENCE[] = {
  {"Which planet is closest to the sun?", {"Mercury", "Venus", "Mars", "Earth"}},
  {"What is H2O?", {"Water", "Salt", "Oxygen", "Sugar"}},
  {"Which planet is called the Red Planet?", {"Mars", "Jupiter", "Venus", "Saturn"}},
  {"Which is the biggest planet of our solar system?", {"Jupiter", "Saturn", "Neptune", "Earth"}},
  {"Which gas do plants take from the air to grow?", {"Carbon dioxide", "Helium", "Hydrogen", "Neon"}},
  {"What pulls things down to the ground?", {"Gravity", "Magnetism", "Friction", "Electricity"}},
  {"At how many degrees Celsius does water freeze?", {"0", "10", "32", "100"}},
  {"What is the chemical symbol for gold?", {"Au", "Ag", "Go", "Gd"}},
  {"How many bones does a grown-up usually have?", {"206", "106", "306", "512"}},
  {"What is the biggest organ of your body?", {"The skin", "The liver", "The heart", "The brain"}},
  {"What carries blood away from the heart?", {"Arteries", "Veins", "Nerves", "Muscles"}},
  {"What is the fastest of these?", {"Light", "Sound", "A rocket", "A jet plane"}},
  {"How long does the Earth take to go around the sun?", {"One year", "One day", "One month", "Ten years"}},
  {"What is hot melted rock called once it is outside the volcano?", {"Lava", "Magma", "Granite", "Coal"}},
  {"What is the middle of an atom called?", {"Nucleus", "Electron", "Molecule", "Shell"}},
  {"Which gas makes party balloons float?", {"Helium", "Oxygen", "Nitrogen", "Carbon dioxide"}},
  {"Which star is closest to Earth?", {"The sun", "The North Star", "Sirius", "Alpha Centauri"}},
  {"What does a geologist study?", {"Rocks", "Stars", "Birds", "Words"}},
  {"Which of these is the hardest?", {"Diamond", "Gold", "Iron", "Marble"}},
  {"Which planet is famous for its big rings?", {"Saturn", "Mars", "Venus", "Mercury"}},
  {"Which part of a plant takes up water from the soil?", {"The roots", "The leaves", "The petals", "The seeds"}},
};
static const Quiz ANIMALS[] = {
  {"Which land animal is the fastest?", {"Cheetah", "Lion", "Horse", "Greyhound"}},
  {"Which animal is the tallest?", {"Giraffe", "Elephant", "Ostrich", "Camel"}},
  {"Which animal is the biggest on Earth?", {"Blue whale", "African elephant", "Whale shark", "Polar bear"}},
  {"How many legs does a spider have?", {"8", "6", "10", "12"}},
  {"How many hearts does an octopus have?", {"3", "1", "2", "5"}},
  {"What is a baby kangaroo called?", {"Joey", "Cub", "Calf", "Kitten"}},
  {"What do giant pandas eat most of the time?", {"Bamboo", "Fish", "Ants", "Nuts"}},
  {"Which of these birds cannot fly?", {"Penguin", "Owl", "Eagle", "Duck"}},
  {"What is a group of lions called?", {"A pride", "A pack", "A flock", "A school"}},
  {"Which mammal can really fly?", {"Bat", "Flying squirrel", "Lemur", "Koala"}},
  {"What is a female deer called?", {"Doe", "Ewe", "Mare", "Sow"}},
  {"What is a baby swan called?", {"Cygnet", "Duckling", "Gosling", "Puffling"}},
  {"What can a caterpillar turn into?", {"A butterfly", "A beetle", "A bee", "A spider"}},
  {"Which animal is known for changing its color?", {"Chameleon", "Hedgehog", "Turtle", "Penguin"}},
  {"How many humps does a Bactrian camel have?", {"2", "0", "1", "3"}},
  {"Which animal carries its young in a pouch?", {"Kangaroo", "Zebra", "Goat", "Otter"}},
  {"Which is the biggest of all cats?", {"Tiger", "Lion", "Leopard", "Cougar"}},
  {"Which is the biggest bird alive?", {"Ostrich", "Emu", "Albatross", "Eagle"}},
  {"Which of these is not a fish?", {"Dolphin", "Tuna", "Shark", "Salmon"}},
  {"How many legs does an insect have?", {"6", "4", "8", "10"}},
  {"What does a beaver build?", {"A dam", "A web", "A hive", "A cave"}},
};
static const Quiz GEOGRAPHY[] = {
  {"What is the capital of France?", {"Paris", "Lyon", "Rome", "Madrid"}},
  {"Which ocean is the biggest?", {"Pacific", "Atlantic", "Indian", "Arctic"}},
  {"What is the capital of Australia?", {"Canberra", "Sydney", "Melbourne", "Perth"}},
  {"On which continent is the Sahara?", {"Africa", "Asia", "Australia", "South America"}},
  {"Which country is the biggest by area?", {"Russia", "Canada", "China", "Brazil"}},
  {"What is the capital of Canada?", {"Ottawa", "Toronto", "Vancouver", "Montreal"}},
  {"Which mountain is the highest above the sea?", {"Mount Everest", "K2", "Kilimanjaro", "Mont Blanc"}},
  {"Which country is shaped like a boot?", {"Italy", "Spain", "Greece", "Portugal"}},
  {"What is the capital of Japan?", {"Tokyo", "Kyoto", "Osaka", "Seoul"}},
  {"How many states does the USA have?", {"50", "48", "49", "52"}},
  {"Which river flows through Egypt?", {"Nile", "Amazon", "Danube", "Ganges"}},
  {"Which is the smallest continent?", {"Australia", "Europe", "Antarctica", "South America"}},
  {"What is the capital of Spain?", {"Madrid", "Barcelona", "Seville", "Lisbon"}},
  {"In which country is the Great Wall?", {"China", "Japan", "India", "Egypt"}},
  {"Where does the Statue of Liberty stand?", {"New York", "Boston", "Chicago", "Miami"}},
  {"What is the capital of Brazil?", {"Brasilia", "Rio de Janeiro", "Sao Paulo", "Buenos Aires"}},
  {"Which US state is the biggest?", {"Alaska", "Texas", "California", "Montana"}},
  {"Which country has a maple leaf on its flag?", {"Canada", "Norway", "Japan", "Austria"}},
  {"In which city is the Colosseum?", {"Rome", "Athens", "Cairo", "Istanbul"}},
  {"Which continent is the coldest?", {"Antarctica", "Europe", "Asia", "North America"}},
  {"What is the line around the middle of the Earth called?", {"Equator", "Horizon", "North Pole", "Orbit"}},
};
static const Quiz FOOD[] = {
  {"What is guacamole made from?", {"Avocado", "Peas", "Cucumber", "Spinach"}},
  {"What is wrapped around most sushi rolls?", {"Seaweed", "Lettuce", "Cabbage", "Bacon"}},
  {"Which country does pizza come from?", {"Italy", "Greece", "France", "Spain"}},
  {"What is hummus made from?", {"Chickpeas", "Lentils", "Peanuts", "Potatoes"}},
  {"Which nut is in marzipan?", {"Almond", "Walnut", "Peanut", "Cashew"}},
  {"What is tofu made from?", {"Soybeans", "Rice", "Wheat", "Corn"}},
  {"What were raisins before they were dried?", {"Grapes", "Plums", "Cherries", "Figs"}},
  {"What is a prune?", {"A dried plum", "A dried grape", "A small pear", "A sour apple"}},
  {"What makes bread dough rise?", {"Yeast", "Salt", "Pepper", "Butter"}},
  {"Which vegetable makes you cry when you cut it?", {"Onion", "Carrot", "Potato", "Cucumber"}},
  {"What is chocolate made from?", {"Cocoa beans", "Coffee beans", "Hazelnuts", "Brown sugar"}},
  {"Which spice comes from a crocus flower?", {"Saffron", "Cinnamon", "Pepper", "Ginger"}},
  {"What do you need most for an omelet?", {"Eggs", "Flour", "Rice", "Bread"}},
  {"Which country do tacos come from?", {"Mexico", "Spain", "Brazil", "Italy"}},
  {"Which pasta is long and thin?", {"Spaghetti", "Penne", "Ravioli", "Farfalle"}},
  {"Where do peanuts grow?", {"Under the ground", "On tall trees", "On a cactus", "In the water"}},
  {"What is sauerkraut made from?", {"Cabbage", "Potatoes", "Onions", "Beets"}},
  {"What is feta?", {"Cheese", "Bread", "Sausage", "Fish"}},
  {"Which fruit wears its seeds on the outside?", {"Strawberry", "Blueberry", "Cherry", "Grape"}},
  {"What is yogurt made from?", {"Milk", "Eggs", "Flour", "Rice"}},
  {"Which of these does a vegan not eat?", {"Cheese", "Bread", "Nuts", "Rice"}},
};
static const Quiz SPORTS[] = {
  {"How many players of one soccer team are on the field?", {"11", "9", "10", "12"}},
  {"How many squares does a chessboard have?", {"64", "48", "72", "100"}},
  {"What is it called when all ten pins fall with the first ball?", {"A strike", "A spare", "A slam", "A homer"}},
  {"How many years are between two Summer Olympics, normally?", {"4", "2", "3", "5"}},
  {"How many rings are on the Olympic flag?", {"5", "4", "6", "7"}},
  {"Which sport uses a shuttlecock?", {"Badminton", "Tennis", "Squash", "Golf"}},
  {"Which chess piece moves in the shape of an L?", {"Knight", "Bishop", "Rook", "Queen"}},
  {"How many cards are in a deck without jokers?", {"52", "48", "50", "54"}},
  {"What is zero called in tennis?", {"Love", "Nil", "Duck", "Zip"}},
  {"How many players of one basketball team are on the court?", {"5", "4", "6", "7"}},
  {"What are three strikes in a row called in bowling?", {"A turkey", "A chicken", "A hat trick", "A full house"}},
  {"Which sport has a birdie, an eagle and a bogey?", {"Golf", "Archery", "Baseball", "Hockey"}},
  {"How many points is the letter Q worth in English Scrabble?", {"10", "5", "8", "12"}},
  {"What do opposite sides of a die add up to?", {"7", "6", "8", "9"}},
  {"How long is a soccer match without extra time?", {"90 minutes", "60 minutes", "80 minutes", "100 minutes"}},
  {"How long is a marathon?", {"26.2 miles", "20 miles", "23.5 miles", "30 miles"}},
  {"Which country does judo come from?", {"Japan", "China", "Korea", "Brazil"}},
  {"How many holes does a full round of golf have?", {"18", "9", "12", "21"}},
  {"Which game with falling blocks was made in 1984?", {"Tetris", "Pong", "Pac-Man", "Snake"}},
  {"Who chases Pac-Man?", {"Ghosts", "Robots", "Dragons", "Spiders"}},
  {"How many players of one volleyball team are on the court?", {"6", "5", "7", "8"}},
};
#define COUNT(a) (int)(sizeof(a) / sizeof(a[0]))
static const struct { const char* name; const Quiz* list; int n; } SETS[] = {
  {"General", GENERAL, COUNT(GENERAL)}, {"Movies & TV", MOVIES, COUNT(MOVIES)}, {"Music", MUSIC, COUNT(MUSIC)}, {"Science", SCIENCE, COUNT(SCIENCE)},
  {"Animals", ANIMALS, COUNT(ANIMALS)}, {"Geography", GEOGRAPHY, COUNT(GEOGRAPHY)}, {"Food", FOOD, COUNT(FOOD)}, {"Sports & Games", SPORTS, COUNT(SPORTS)}};
static Question* mine = nullptr;
static int mineN = 0;

void ownQuiz(Question* list, int n) { mine = list; mineN = list ? n : 0; }
int questions(const char* set) {
  bool all = !set || !*set;
  int n = all || !strcmp(set, "Mine") ? mineN : 0;
  for (auto& s : SETS) if (all || !strcmp(set, s.name)) n += s.n;
  return n;
}
void question(const char* set, int i, Question& q) {
  bool all = !set || !*set;
  q = Question{"", {"", "", "", ""}, "", 0};
  for (auto& s : SETS) if (all || !strcmp(set, s.name)) {
    if (i < s.n) {
      q.text = s.list[i].text;
      q.set = s.name;
      q.right = (i * 7 + i / 3) & 3;
      for (int k = 0; k < 4; k++) q.options[(q.right + k) & 3] = s.list[i].options[k];
      return;
    }
    i -= s.n;
  }
  if (i >= 0 && i < mineN) q = mine[i];
}
int quizSets(const char** to, int most) {
  int n = 0;
  for (auto& s : SETS) if (n < most) to[n++] = s.name;
  if (mineN && n < most) to[n++] = "Mine";
  return n;
}

// ---------------------------------------------------------------- "Who is the spy?" and "Draw and guess"
struct Word { const char *word, *kind; };
static const Word WORDS[] = {
#define K "Animal"
  {"Elephant", K}, {"Penguin", K}, {"Giraffe", K}, {"Octopus", K}, {"Snail", K}, {"Butterfly", K}, {"Shark", K}, {"Hedgehog", K}, {"Kangaroo", K}, {"Owl", K}, {"Turtle", K}, {"Crocodile", K},
  {"Monkey", K}, {"Spider", K}, {"Horse", K}, {"Rabbit", K}, {"Bee", K}, {"Frog", K}, {"Whale", K}, {"Flamingo", K},
#undef K
#define K "Food"
  {"Pizza", K}, {"Ice cream", K}, {"Banana", K}, {"Hamburger", K}, {"Popcorn", K}, {"Spaghetti", K}, {"Pancake", K}, {"Watermelon", K}, {"Sushi", K}, {"Cheese", K}, {"Donut", K}, {"Birthday cake", K},
  {"Carrot", K}, {"Egg", K}, {"Taco", K}, {"Pineapple", K}, {"Sandwich", K}, {"Cookie", K},
#undef K
#define K "Place"
  {"Beach", K}, {"Library", K}, {"Airport", K}, {"Zoo", K}, {"Hospital", K}, {"School", K}, {"Movie theater", K}, {"Castle", K}, {"Farm", K}, {"Playground", K}, {"Museum", K}, {"Swimming pool", K},
  {"Supermarket", K}, {"Campsite", K}, {"Desert", K}, {"Island", K}, {"Gas station", K}, {"Bakery", K},
#undef K
#define K "Thing at home"
  {"Toothbrush", K}, {"Umbrella", K}, {"Refrigerator", K}, {"Vacuum cleaner", K}, {"Alarm clock", K}, {"Pillow", K}, {"Scissors", K}, {"Mirror", K}, {"Candle", K}, {"Ladder", K}, {"Bathtub", K}, {"Key", K},
  {"Washing machine", K}, {"Teapot", K}, {"Couch", K}, {"Light bulb", K}, {"Broom", K}, {"Backpack", K},
#undef K
#define K "Job"
  {"Firefighter", K}, {"Astronaut", K}, {"Dentist", K}, {"Magician", K}, {"Chef", K}, {"Pilot", K}, {"Police officer", K}, {"Hairdresser", K}, {"Farmer", K}, {"Clown", K}, {"Teacher", K}, {"Photographer", K},
#undef K
#define K "Gets you around"
  {"Bicycle", K}, {"Submarine", K}, {"Helicopter", K}, {"Hot air balloon", K}, {"Skateboard", K}, {"Tractor", K}, {"Sailboat", K}, {"Rocket", K}, {"School bus", K}, {"Train", K}, {"Canoe", K}, {"Motorcycle", K},
#undef K
#define K "Outside"
  {"Rainbow", K}, {"Volcano", K}, {"Waterfall", K}, {"Lightning", K}, {"Snowman", K}, {"Cactus", K}, {"Moon", K}, {"Campfire", K}, {"Mushroom", K}, {"Tornado", K}, {"Palm tree", K}, {"Sunflower", K}, {"Mountain", K}, {"Cave", K},
#undef K
#define K "Something to wear"
  {"Glasses", K}, {"Sock", K}, {"Crown", K}, {"Scarf", K}, {"Boots", K}, {"Swimsuit", K}, {"Necklace", K}, {"Gloves", K}, {"Tie", K}, {"Pajamas", K},
#undef K
#define K "Sport or hobby"
  {"Bowling", K}, {"Fishing", K}, {"Skiing", K}, {"Surfing", K}, {"Chess", K}, {"Basketball", K}, {"Tennis", K}, {"Yoga", K}, {"Dancing", K}, {"Golf", K}, {"Boxing", K}, {"Karaoke", K},
#undef K
#define K "From stories"
  {"Dragon", K}, {"Mermaid", K}, {"Vampire", K}, {"Unicorn", K}, {"Robot", K}, {"Pirate", K}, {"Ghost", K}, {"Wizard", K}, {"Santa Claus", K}, {"Superhero", K}, {"Treasure map", K}, {"Alien", K},
#undef K
#define K "Music or party"
  {"Guitar", K}, {"Drums", K}, {"Balloon", K}, {"Fireworks", K}, {"Piano", K}, {"Trumpet", K}, {"Present", K}, {"Microphone", K},
#undef K
};
int words() { return COUNT(WORDS); }
void wordAt(int i, const char*& word, const char*& kind) { word = WORDS[i].word; kind = WORDS[i].kind; }

// ---------------------------------------------------------------- "Would you rather..."
static const char* const RATHER_LIST[][2] = {
  {"be able to fly", "be invisible"}, {"have a pet dragon", "have a pet unicorn"}, {"always have to sing", "always have to dance"}, {"eat only pizza", "eat only pancakes"},
  {"live in a tree house", "live on a boat"}, {"talk to animals", "speak every language"}, {"travel to the past", "travel to the future"}, {"never use a phone again", "never eat dessert again"},
  {"have a nose like an elephant", "have a neck like a giraffe"}, {"be ten minutes late every time", "be an hour early every time"}, {"sleep in a tent", "sleep in a castle"}, {"have summer all year", "have winter all year"},
  {"fight one horse-sized duck", "fight 100 duck-sized horses"}, {"be the funniest in the room", "be the smartest in the room"}, {"wear pajamas every day", "wear a suit every day"}, {"have three arms", "have three legs"},
  {"explore the deep sea", "explore outer space"}, {"laugh at every wrong moment", "cry at every movie"}, {"give up cheese", "give up chocolate"}, {"win a cooking show", "win a dance show"},
  {"have a robot that cleans", "have a robot that cooks"}, {"only whisper", "only shout"}, {"swim with dolphins", "run with horses"}, {"have hands made of jelly", "have feet made of rubber"},
  {"live without music", "live without movies"}, {"be famous now", "be remembered in 200 years"}, {"find a treasure map", "find a secret door"}, {"have a rewind button", "have a pause button"},
  {"eat a raw onion", "eat a whole lemon"}, {"always know the time", "always know the way"}, {"be a cat for a day", "be a bird for a day"}, {"smell like popcorn", "smell like fresh bread"},
  {"have hiccups for a week", "have a song stuck for a month"}, {"meet your great-grandparents", "meet your great-grandchildren"}, {"skip every line", "always find a parking spot"}, {"read minds", "move things with your mind"},
  {"have breakfast in Paris", "have dinner in Tokyo"}, {"walk on the moon", "dive to a shipwreck"}, {"only eat with your hands", "only eat with a giant spoon"}, {"have a slide in your house", "have a trampoline in your house"},
  {"lose your keys every day", "lose your phone once a month"}, {"be a famous singer", "be a famous actor"}, {"have purple hair", "have green teeth"}, {"always tell the truth", "always keep a secret"},
  {"spend a night in a museum", "spend a night in a toy store"}, {"live in a snow globe", "live in a sandcastle"}, {"be too hot", "be too cold"}, {"get up at five every day", "go to bed at eight every day"},
  {"be a wizard", "be a superhero"}, {"have dogs that talk", "have cats that obey"}, {"drink every meal", "chew every drink"}, {"have no homework or chores", "have no traffic ever again"},
  {"ride a roller coaster ten times", "watch ten movies in a row"}, {"wear wet socks", "wear shoes that are too small"}, {"have a tail", "have cat ears"}, {"know how every movie ends", "never know how a movie ends"},
  {"have a tiny elephant", "have a giant hamster"}, {"be stuck on an island alone", "be stuck there with a loud parrot"}, {"grow your own food", "sew your own clothes"}, {"win a trip for two", "win free pizza for ten years"},
  {"play in a band", "play in a World Cup final"}, {"only eat spicy food", "only eat plain food"}, {"have a clone", "have a time machine that is slow"}, {"clean the bathroom", "do the dishes for a week"},
  {"sneeze glitter", "burp bubbles"}, {"be a giant", "be tiny like a mouse"}, {"have a photo with a famous person", "have dinner with a stranger"}, {"forget every name", "forget every face"},
  {"dance in front of everyone", "sing in front of everyone"}, {"have a treehouse office", "have an office at the beach"}, {"live where it always rains", "live where it is always windy"}, {"have ten brothers", "have ten sisters"},
  {"eat dessert first", "eat dinner for breakfast"}, {"be able to stop time", "be able to jump over houses"}, {"get a love letter", "get a treasure chest"}, {"drive a race car", "drive a bulldozer"},
  {"have a personal chef", "have a personal driver"}, {"be the hero of a book", "be the villain of a movie"}, {"have a magic carpet", "have a magic backpack"}, {"camp in the jungle", "camp at the South Pole"},
  {"only wear one color", "never wear the same thing twice"}, {"catch every fish", "hit every target"},
};
int rathers() { return COUNT(RATHER_LIST); }
void ratherAt(int i, const char*& a, const char*& b) { a = RATHER_LIST[i][0]; b = RATHER_LIST[i][1]; }

// ---------------------------------------------------------------- "Who is most likely to ..."
static const char* const LIKELY_LIST[] = {
  "laugh at the wrong moment", "become famous", "fall asleep during a movie", "forget why they walked into a room", "win a dance battle", "eat the last slice of pizza", "get lost with a map in hand",
  "adopt ten cats", "talk to a plant", "survive on a desert island", "sing in the shower", "be late for their own party", "become president", "cry at a cartoon", "send a message to the wrong person",
  "make friends with a stranger in line", "burn the toast", "win a quiz show", "climb a mountain", "buy something they never use", "scream at a spider", "befriend a ghost", "live to be 100",
  "start singing karaoke first", "trip over nothing", "lose their phone while holding it", "write a book", "run a marathon", "travel to space", "dance when nobody else dances", "eat breakfast for dinner",
  "invent something crazy", "wear two different socks", "win at hide and seek", "stay up all night", "know all the lyrics", "open a restaurant", "give the best hugs", "win an eating contest", "have a secret talent",
  "become a superhero", "spill a drink today", "tell the worst jokes", "tell the best stories", "pack too much for a short trip", "sleep through an alarm", "make everyone laugh", "read the last page first",
  "talk in their sleep", "forget a birthday", "bring snacks for everyone", "move to another country", "fix anything with tape", "take 100 photos of their food", "win an argument", "get a parking ticket",
  "keep a dinosaur as a pet", "become a millionaire", "cheat at a board game", "clean up after the party", "plan a surprise party", "win the lottery and lose the ticket",
};
int likelies() { return COUNT(LIKELY_LIST); }
const char* likelyAt(int i) { return LIKELY_LIST[i]; }
}  // namespace guest

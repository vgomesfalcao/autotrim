# AutoTrim

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/vgomesfalcao/autotrim)](https://github.com/vgomesfalcao/autotrim/releases)
[![Build: JUCE 8](https://img.shields.io/badge/JUCE-8-orange.svg)](https://juce.com)

Plugin de áudio (C++ / [JUCE 8](https://juce.com)) que regula automaticamente o ganho (trim) de cada canal com base no nível medido, com um **painel de controle** central que mede e regula todos os canais de uma vez.
<img width="580" height="823" alt="image" src="https://github.com/user-attachments/assets/97bbb698-ec59-4fd4-94ec-37e898ba869c" />

> AU + VST3 para macOS estão disponíveis em [Releases](https://github.com/vgomesfalcao/autotrim/releases).

## Visão geral

O AutoTrim tem dois modos de operação numa mesma instância:

- **Modo canal** — inserido em uma track, mede o sinal e aplica o trim daquele canal, com automações ao vivo opcionais (rider, AGC, Clip Guard).
- **Modo painel de controle** — uma instância qualquer (ex.: no master) marcada como painel lista todos os canais e mede/regula todos de uma vez. Nesse modo a instância é **só gerenciamento**: o áudio passa intocado por ela (sem ganho, rider ou proteção).

Target, trim, automação, rider, AGC e Clip Guard são **parâmetros do host** (automatizáveis e salvos na sessão); nome, modo painel e as configurações globais do painel também são salvos.

## Instalação nos canais

- Insira o **AutoTrim** em todos os canais da sessão.
- Em cada instância (modo canal), defina o **nome** do canal e o **Target** de pico (dBFS), veja o trim aplicado e ligue/desligue a **Automação** e o **Rider** (modo contínuo).
- Em uma instância qualquer (ex.: no master), marque **"Usar esta instância como painel de controle"**: ela lista todos os canais com o nível de entrada (pré-trim) ao vivo, o trim atual, o **perfil do rider** e o toggle de automação de cada um.

### Ordem da lista

- A lista segue a **ordem de registro** dos plugins (geralmente a ordem das tracks na sessão logo após abrir, mas hosts não garantem isso — reordenar tracks depois, ou inserir uma instância nova, não reordena a lista).
- Use as setinhas **▲▼** ao lado de cada canal para ajustar a ordem manualmente. A ordem é **salva por canal** e sobrevive a fechar e reabrir a sessão. O modo compacto segue a mesma ordem.

## Medição de ganho

No painel, configure a **duração da medição** (padrão 5 s) e o **limite de trim ±dB** (padrão ±36, ajustável até ±60) e clique em **"Regular ganhos de todos os canais"**.

A medição é **armada por canal**: cada canal fica "aguardando sinal" e a janela só começa a contar quando o sinal chega nele — fontes que tocam em momentos isolados (tons, surdo) são capturadas quando tocarem. Em canais de instrumento/voz a medição arma no limiar de **Sensibilidade do canal** (Avançado); canais de **bateria armam de outra forma** (ver abaixo).

Ao fim, o canal recebe `trim = target − nível medido` (limitado ao ±limite). Um canal sem sinal em 90 s fica intocado. Canal com pico abaixo de **-60 dBFS** durante a medição é marcado **"sem sinal"** e ignorado.

Há **dois modos de medição, com parâmetros independentes no painel**, mais um switch por canal para calibrar pela média ou pelo pico.

### Instrumentos (contínuos) vs bateria (percussivos)

- **Instrumentos (contínuos)** — medem por uma **janela em segundos** (padrão 5 s) que só conta enquanto há sinal acima da Sensibilidade: a média dos picos de blocos de 0.5 s.
- **Bateria (percussivos)** — medem por uma **janela de escuta** (padrão 60 s, ajustável de 20 a 120 s no campo "Medição — bateria (s)" do painel), não por contagem de batidas. Uma fonte como o tom pode entrar só no primeiro refrão da música; uma meta de "N batidas" fecharia em cima do vazamento do resto do kit antes de o tom tocar, ou exigiria um número de batidas irreal. No **modo pico** (padrão) esperar a janela é seguro: o toque direto é, por construção, o som mais alto naquele microfone, então vazamento nunca vence — só precisa de tempo para acontecer. Uma batida solitária muito mais alta que as demais (esbarrão no mic, baqueta na borda) não vira sozinha a referência — precisa de uma segunda batida próxima que a corrobore, senão o pico seguinte é usado. No **modo média**, o nível ainda usa a **média com gate dos picos das batidas** (estilo BS.1770): batidas mais de 6 dB abaixo da referência — o P90 das batidas, ou o 2º hit mais forte quando há poucas — são vazamento/ghost notes e ficam fora da média.
  - **Armagem relativa ao próprio ruído do canal**: em vez de um limiar fixo em dBFS, a bateria arma **15 dB acima do piso do próprio canal** (vazamento sustentado + ruído de fundo, medido continuamente, não só durante a medição). Mudar o ganho do pré-amp antes do AutoTrim desloca o piso e as batidas juntos — a decisão não muda. Um canal só com ruído nunca arma e termina "sem sinal", sem aplicar ganho nenhum.
  - **Botão "Concluir agora"** (no plugin do canal e na linha do painel) encerra a janela na hora com o que já foi capturado, sem esperar o resto do tempo — útil assim que o tom tocar o suficiente. No modo compacto, o mesmo botão que mede/cancela vira "Fim" durante uma medição de bateria; cancelar de verdade (descartando a captura) continua disponível no painel completo.

### Média vs pico mais alto

Por padrão o nível medido é o **pico mais alto** capturado na janela/batidas (calibração segura).

O switch **"Medir pelo pico mais alto (em vez da média)"** no **Avançado** vem **ligado por padrão**. Desligue-o para calibrar pela **média** dos picos — melhor para fontes onde o nível típico importa mais que um estouro isolado.

### Proteção contra picos frequentes (modo média)

Vale só no modo **média** (o modo pico já calibra pelo mais alto). Depois de calibrar pela média, o AutoTrim confere a frequência dos picos altos:

- Se picos altos forem **frequentes** — pelo menos a % configurada no painel (**"Picos frequentes (%)"**, padrão **10%**, ajustável de 5 a 50%) dos picos capturados ficam mais de **3 dB acima da média** (ou seja, o ganho rodaria quente) — o nível é puxado para trás de modo que o pico mais alto caia **no máximo 3 dB acima do target**.
- Um pico avulso/esporádico (abaixo da %) é deixado em paz e mantém a média.

### Sensibilidade e vazamento

- A janela **só conta enquanto há sinal acima da Sensibilidade** — uma pausa não consome o tempo, então o padrão pode ser curto (5 s) mesmo para fontes com respiros. Vale para **instrumentos/voz**; em **bateria** a medição arma pelo piso do próprio canal (ver acima), e a Sensibilidade governa só o rider (abaixo).
- Canal de instrumento/voz com muito vazamento: suba a Sensibilidade dele acima do vazamento para que só o toque direto dispare a medição.

### Regulagem individual e reset

- Além do "Regular ganhos de todos os canais", há regulagem individual: botão **"Regular ganho"** no plugin do canal e botão **"Reg"** em cada linha do painel/modo compacto. Numa medição de bateria em andamento, o mesmo botão vira **"Concluir agora"** e encerra a janela na hora com o que já foi capturado.
- **"Regular rápido"** (plugin do canal) / **"Rápido"** (linha do painel e modo compacto) — mede numa janela curta fixa (2 s contínuo, 5 s bateria) em vez da configurada no painel. Para fontes que respondem com frequência (bumbo, caixa, voz, e outras onde o sinal chega rápido e repetido), a janela padrão é tempo desperdiçado; esse botão mede rápido mesmo assim. Some durante uma medição em andamento que não seja de bateria (aí só "Cancelar" está disponível).
- O botão **"Zerar ganhos"** no painel coloca o Ganho de todos os canais em 0 dB e limpa rider/AGC/proteção (com **confirmação**, para um clique errado não apagar a calibração no meio da live).

## Modos automáticos ao vivo

### Rider (modo contínuo, por canal)

O **rider** mantém o nível no target com **perfis por tipo de fonte** — o preset pré-seleciona o perfil, mas você pode trocá-lo livremente no dropdown "Perfil do rider":

| Perfil | Detector | Sobe / Desce (padrão) | Ride | Sensibilidade padrão | Retorno em pausa |
|---|---|---|---|---|---|
| **Voz** | pico com hold deslizante de 2.5 s | 2.5 / 6 dB/s | ±6 dB | -45 dBFS | 2 dB/s |
| **Instrumento** | pico com hold deslizante de 3 s | 1.5 / 6 dB/s | ±4 dB | -50 dBFS | 1 dB/s |
| **Bateria** | média com gate dos picos das últimas 8 batidas (janela 50 ms, retrigger 100 ms) | 4 / 8 dB/s | ±4 dB | -40 dBFS | 0.5 dB/s |

- A **Velocidade** do rider (taxa de subida, em dB/s) é editável em **Avançado** (0.5–15 dB/s); a descida mantém a proporção do perfil (atenuar é sempre mais rápido que subir). Os padrões seguem as referências profissionais: Voz em nível de frase (Vocal Rider "Slow" ≈ 1.5–3 dB/s), Instrumento nota a nota (Bass Rider segura o ganho dentro da nota), Bateria rápida para convergir em poucas batidas (Drum Leveler salta para o novo ganho a cada hit). Trocar o perfil (ou aplicar um preset) restaura a velocidade padrão dele.
- O ride é um **offset limitado em volta do trim medido** (não mexe no parâmetro Trim) — segurança contra o ganho fugir do calibrado.
- **Sensibilidade** (por canal): abaixo dela o rider não persegue ruído/vazamento; o offset desliza de volta ao trim medido. Trocar o perfil restaura a sensibilidade padrão dele.
- Bateria é por batida (estilo Drum Leveler): rider contínuo bombearia entre os hits. O nível é a **média com gate** das últimas 8 batidas (mesmo estimador da medição) — batidas mais de 6 dB abaixo da referência (vazamento, ghost notes) ficam de fora, para o rider não subir demais achando que o canal está fraco.
- Zona morta de ±1 dB em volta do target: trim correto fica intocado.

### AGC (desligado por padrão)

Ativável em Avançado — funciona bem para algumas fontes, não todas. Fica **observando o tempo todo** o pico recente do canal, ignorando o que está abaixo da Sensibilidade (ruído de fundo/vazamento).

- **Quando age**: quando percebe que o nível do programa **mudou de forma permanente** — ficou mais de 3 dB fora do target pelo **Tempo do AGC** (padrão 12 s de programa, editável em Avançado de 3 a 20 s; troca de música, timbre que mudou no meio da música) — ele aplica uma correção em um passo, como uma re-medição, limitada ao **Máx. do AGC** (padrão ±10 dB, editável em Avançado de 1 a 20 dB).
- **Offset separado, em amarelo**: a correção é um **offset separado do Ganho medido**, mostrado **em amarelo** (medidor de saída, knob e visor de Ganho, badge `AGC` no canal, status no painel). O Ganho calibrado nunca é reescrito, e **3 segundos de silêncio** (abaixo da Sensibilidade) zeram a correção, devolvendo o canal ao ganho medido.
- **Bail-out de solo**: se qualquer boost do AGC estiver ativo e a saída ficar **sustentada** acima de `target + 5 dB` (solo de guitarra repentino depois de um trecho baixo), o boost cai a zero — a fonte alta prova que a calibração medida estava certa. "Sustentado" é tempo acumulado acima do limiar tolerando os vãos entre as notas: um solo palhetado dispara em ~1 s, mas um spike isolado (esbarrão no mic, pick scrape) nunca acumula o suficiente e o boost sobrevive. No bail o offset do rider também é zerado, para a queda combinada não enterrar o solo abaixo do target.
- **Avaliação pré-rider e pré-Clip Guard**: o AGC julga só a calibração base, então correções temporárias nunca mascaram a mudança permanente (o rider passa a trabalhar em volta da base corrigida). Não é um rider: nada acontece em pausas, viradas ou variações momentâneas.

### Clip Guard (ligado por padrão)

Desligável em Avançado. Se a saída passar de **0 dBFS** (clip digital real) **5 vezes em 3 segundos** (overload contínuo conta 1 evento a cada 300 ms), o plugin corta automaticamente um offset de trim para trazer o pior pico de volta ao target (corte máximo −12 dB).

- O ajuste aparece **em vermelho** (badge `CLIP` no canal, status no painel, nome em vermelho no modo compacto).
- O corte é **temporário**: após 5 s sem picos acima de 0 dBFS e com folga no sinal, ele devolve o ganho a 0.5 dB/s até zerar (sinal quente voltando reativa o corte). Uma nova medição também zera o corte.

## Painel de controle

- **Lista de canais** — nível de entrada (pré-trim) ao vivo, trim atual, perfil do rider e toggle de automação de cada canal. O medidor de entrada **não tem peak-hold**; a leitura numérica fica em uma **calha escura fixa à direita da barra**.
- **Ordem** — definida pelas setinhas **▲▼**, salva por canal (ver [Ordem da lista](#ordem-da-lista)).
- **Reset** — "Zerar ganhos" (com confirmação) zera o Ganho de todos os canais e limpa rider/AGC/proteção.
- **Modo compacto** — mostra o Ganho calibrado de cada canal como **valor somente leitura** (sem knob — é uma tela para acompanhar a live, não para ajustar), em amarelo quando o AGC está corrigindo, com o nome em vermelho quando o Clip Guard atua. Cada linha também tem os toggles de **Automação** e **Fase invertida**, e os botões **Reg/X** (regular/cancelar) e **Rápido/Fim** (regulagem rápida / concluir agora em bateria) — a mesma regulagem individual do painel completo, sem precisar expandir.

## Avançado (parâmetros por canal)

A seção **Avançado** (fechada por padrão no plugin do canal) concentra o que não é do dia a dia. As demais funções automáticas já têm interruptor próprio no card principal: **Automação** (desliga tudo — o plugin vira passthrough) e **Rider**. Medição só acontece quando você pede (botão), então não tem toggle.

| Parâmetro | Padrão | O que faz |
|---|---|---|
| **Target** | — (dBFS) | Nível de pico alvo do canal; base do trim (`trim = target − nível medido`) e referência do rider/AGC/Clip Guard. |
| **Sensibilidade** | por perfil (Voz -45 / Instrumento -50 / Bateria -40 dBFS) | Limiar abaixo do qual o sinal é ignorado pelo rider/AGC. Em Voz/Instrumento também arma a medição; em **Bateria a medição não usa mais este valor** (arma pelo piso do próprio canal — ver [Medição de ganho](#medição-de-ganho)), então aqui ele só afeta o rider. |
| **Velocidade do rider** | por perfil (Voz 2.5 / Instrumento 1.5 / Bateria 4 dB/s) | Taxa de subida do rider, 0.5–15 dB/s; a descida mantém a proporção do perfil. |
| **Tempo do AGC** | 12 s | Tempo de programa fora do target (>3 dB) que caracteriza mudança permanente antes do AGC corrigir; 3–20 s. |
| **Máx. do AGC** | ±10 dB | Correção máxima que o AGC pode aplicar; 1–20 dB. |
| **Clip Guard** | ligado | Corte automático quando a saída clipa (0 dBFS, 5×/3 s), corte máximo −12 dB. |
| **AGC** | desligado | Correção automática de mudanças permanentes de nível do programa. |
| **Medir pelo pico mais alto (em vez da média)** | ligado | Calibra pelo pico máximo capturado; desligado, calibra pela média dos picos. |
| **Inverter fase (polaridade)** | desligado | Inverte o sinal do canal (troca o sinal de cada amostra) antes de qualquer outra coisa — medição, rider, medidores, tudo lê o valor absoluto, então nada disso muda. Para mic com o cabo invertido ou alinhar fase com outra fonte do mesmo instrumento (ex.: cima/baixo da caixa). |

## Build no Linux (via Docker)

Requer apenas Docker; tudo roda no container:

```sh
scripts/docker-build.sh          # configura + compila (VST3 + testes)
scripts/docker-build.sh test     # compila e roda os testes de DSP
```

O VST3 sai em `build/AutoTrim_artefacts/Release/VST3/AutoTrim.vst3`. Para testar no Reaper/Bitwig, copie para `~/.vst3/`.

## Build no macOS (AU + VST3 para o Logic)

O JUCE gera **Audio Unit nativamente** — sem wrapper. No Mac (Xcode CLT + CMake):

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build --config Release
```

Os bundles saem em `build/AutoTrim_artefacts/Release/`:
- `AU/AutoTrim.component` → copie para `~/Library/Audio/Plug-Ins/Components/`
- `VST3/AutoTrim.vst3` → `~/Library/Audio/Plug-Ins/VST3/`

Valide com `auval -v aufx Atrm Vgfa` e abra o Logic (se não aparecer, reinicie o Logic ou rode `killall -9 AudioComponentRegistrar`).

## Simulador offline (testar com lives gravadas)

O alvo `autotrim-sim` roda o **processor real** sobre um WAV/AIFF/MP3 (um canal
gravado de uma live) e imprime a trajetória do ganho com timestamp: medição,
correções e bail-outs do AGC, cortes do Clip Guard, e **bumps** (variação de
ganho > 3 dB em 100 ms fora da aplicação da medição). Sai com código 0 quando
não há bumps nem clipping — dá para usar gravações reais como teste de
regressão.

```sh
scripts/docker-build.sh   # compila também o autotrim-sim
build/autotrim_sim_artefacts/Release/autotrim-sim testdata/guitarra.wav \
    --target -12 --profile instrumento --rider --agc --meas 30 --csv traj.csv

# Canal de bateria (tom): --drumwindow define a janela de escuta (padrão 60 s)
build/autotrim_sim_artefacts/Release/autotrim-sim testdata/tom.wav \
    --target -10 --profile bateria --drumwindow 60 --csv traj.csv
```

Coloque os arquivos em `testdata/` (ignorado pelo git). O CSV opcional tem a
trajetória por bloco (entrada, saída, trim, rider, AGC, clip) para plotar.

## Roadmap

- **Sidechain de música (estilo Vocal Rider)**: subir a voz automaticamente quando a banda cresce, alimentando o rider com um sidechain do mix. Pesquisado e especificado, deixado para depois por complexidade × retorno (ver Waves Vocal Rider: parâmetro "Music Sensitivity").
- **Aprender o vazamento de bateria pelas outras peças**: quando o bumbo/caixa dispara e um canal de tom não tem toque direto, o que aparece no mic do tom é vazamento por definição — dá para medir esse vazamento dentro do próprio canal (sem comparar nível entre canais, que já foi tentado e revertido por pré-amps não serem comparáveis). Precisa degradar bem quando bumbo/caixa não têm AutoTrim inserido.
- Levar a armagem relativa ao piso e o passa-alta do detector também para o **rider de bateria** (hoje só a medição usa esse critério; o rider continua na Sensibilidade absoluta).
- Aproximação de "Spill" (rejeição de vazamento) mais inteligente para instrumentos/voz, se necessário na prática.

## Limitações conhecidas

- **"Regular rápido" em modo pico pode calibrar levemente mais quente que a janela cheia**: com menos tempo de captura, o pico mais alto real da fonte pode ainda não ter acontecido, então o pico visto até ali fica um pouco abaixo do verdadeiro e o ganho aplicado fica um pouco acima do que a janela completa aplicaria (testado: ~1.4 dB de diferença numa voz). Para fontes que respondem com frequência (bumbo, voz) isso tende a ser pequeno; para calibração mais conservadora, use "Regular ganho" (janela completa).
- O painel enxerga apenas instâncias carregadas **no mesmo processo** do host. Funciona no Logic (AUv2 in-process, padrão), Reaper, Bitwig etc.; não funciona se o host isolar plugins em processos separados (sandbox AUv3, "separate process" do Bitwig).
- Waves eMotion LV1 não aceita plugins de terceiros; para uso ao vivo, uma opção é o Waves SuperRack Performer (VST3).
- A armagem relativa da medição de bateria depende de o vazamento sustentado ficar pelo menos ~15 dB abaixo do toque direto no próprio microfone. Num kit muito abafado ou mic mal posicionado, onde esse vão não existe, a medição captura vazamento demais como se fossem batidas — o sintoma é visível (contador de batidas subindo rápido demais) e o ajuste, por ora, é de posicionamento/mixagem, não um parâmetro no painel.

## Estrutura do projeto

- `src/PluginProcessor.*` — AudioProcessor, parâmetros, `processBlock()` (metering, trim suavizado, medição, rider)
- `src/Registry.*` — registro global de instâncias + configurações do painel
- `src/Dsp.h` — matemática de ganho/rider/envelope (pura, testável sem JUCE)
- `src/Measurement.*` — orquestração da medição em massa
- `src/PluginEditor.*`, `src/LookAndFeel.h` — GUI (modo canal e modo painel)
- `tests/DspTests.cpp` — testes unitários do DSP
- `docker/`, `scripts/docker-build.sh` — build containerizado
- `.github/workflows/release.yml` — CI que builda e publica AU + VST3 numa release
- `archive/rust-nih-plug/` — versão anterior em Rust (arquivada)

## Como contribuir

Contribuições são bem-vindas! Veja o [CONTRIBUTING.md](CONTRIBUTING.md) para o
fluxo de build (Docker/macOS), como rodar os testes, o simulador offline e os
padrões de código. Participantes seguem o [Código de Conduta](CODE_OF_CONDUCT.md).

- **Bugs e ideias**: abra uma [issue](https://github.com/vgomesfalcao/autotrim/issues).
- **Código**: faça um fork, crie um branch, rode `scripts/docker-build.sh test`
  e abra um Pull Request.

## Licença

Distribuído sob a **GNU General Public License v3.0** — veja [LICENSE](LICENSE).

O AutoTrim usa o [JUCE](https://juce.com) sob a licença gratuita, que exige que
projetos derivados sejam GPL (v3). Se você fizer um fork para uso fechado/
comercial, precisará de uma licença comercial do JUCE.

